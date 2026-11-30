"""Run the VUPRS beamforming simulation and produce the three figure sets.

Usage:
    python main.py                  # all three tasks
    python main.py --task 1         # FIR response / error only
    python main.py --task 2 --algorithm cbf
    python main.py --task 3 --ideal-positions
"""

from __future__ import annotations

import argparse
from dataclasses import replace
from pathlib import Path

from config import DEFAULT_FIGURE_DIR, load_simulation_config
from plotting import figure_fir_response, figure_scan, figure_system_response
from simulation import run_simulation


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--task", choices=["1", "2", "3", "all"], default="all")
    parser.add_argument("--algorithm", choices=["cbf", "mvdr", "dcrcb"], default="dcrcb")
    parser.add_argument("--frames", type=int, default=None, help="covariance frames to accumulate")
    parser.add_argument("--fir-length", type=int, default=None, help="FIR length L (default: fir_config.json)")
    parser.add_argument("--source-alt", type=float, default=None, help="desired source altitude (deg)")
    parser.add_argument("--source-az", type=float, default=None, help="desired source azimuth (deg)")
    parser.add_argument(
        "--ideal-positions",
        action="store_true",
        help="disable the random microphone position errors in the scene",
    )
    parser.add_argument(
        "--dcrcb-radius-mm",
        type=float,
        default=None,
        help="DCRCB steering-error radius in mm (default: 2 mm)",
    )
    parser.add_argument(
        "--dcrcb-fallback",
        choices=["mvdr", "cbf"],
        default=None,
        help="fallback for a DCRCB bin with no root (default: cbf)",
    )
    parser.add_argument(
        "--weight-smoothing",
        type=int,
        default=None,
        help="complex-weight moving-average length in bins (0 = auto N/L, 1 = off)",
    )
    parser.add_argument(
        "--bandpass-transition-bins",
        type=int,
        default=None,
        help="bandpass transition width in bins (default: 40)",
    )
    parser.add_argument(
        "--scan-method",
        choices=["capon", "cbf"],
        default=None,
        help="scan spatial spectrum (default: capon; cbf = server scan)",
    )
    parser.add_argument("--outdir", type=Path, default=DEFAULT_FIGURE_DIR)
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    config = load_simulation_config(algorithm=args.algorithm)

    if args.frames is not None:
        if args.frames < 1:
            raise SystemExit("--frames must be positive")
        config = replace(config, beamforming=replace(config.beamforming, covariance_frames=args.frames))
    if args.fir_length is not None:
        if not 16 <= args.fir_length <= 512:
            raise SystemExit("--fir-length must be in [16, 512]")
        config = replace(config, beamforming=replace(config.beamforming, fir_length=args.fir_length))
    if args.dcrcb_radius_mm is not None:
        if args.dcrcb_radius_mm <= 0.0:
            raise SystemExit("--dcrcb-radius-mm must be positive")
        config = replace(
            config,
            beamforming=replace(
                config.beamforming, dcrcb_error_radius=args.dcrcb_radius_mm / 1000.0
            ),
        )
    if args.dcrcb_fallback is not None:
        config = replace(
            config,
            beamforming=replace(config.beamforming, dcrcb_fallback=args.dcrcb_fallback),
        )
    if args.weight_smoothing is not None:
        if args.weight_smoothing < 0:
            raise SystemExit("--weight-smoothing must be >= 0")
        config = replace(
            config,
            beamforming=replace(config.beamforming, weight_smoothing_bins=args.weight_smoothing),
        )
    if args.bandpass_transition_bins is not None:
        if args.bandpass_transition_bins < 1:
            raise SystemExit("--bandpass-transition-bins must be >= 1")
        config = replace(
            config,
            beamforming=replace(
                config.beamforming,
                bandpass_transition_bins=args.bandpass_transition_bins,
            ),
        )
    if args.scan_method is not None:
        config = replace(
            config,
            beamforming=replace(config.beamforming, scan_method=args.scan_method),
        )
    if args.source_alt is not None or args.source_az is not None or args.ideal_positions:
        scene = config.scene
        config = replace(
            config,
            scene=replace(
                scene,
                source_alt=scene.source_alt if args.source_alt is None else args.source_alt,
                source_az=scene.source_az if args.source_az is None else args.source_az,
                position_error_radius_m=0.0 if args.ideal_positions else scene.position_error_radius_m,
            ),
        )

    print("Running VUPRS beamforming simulation ...")
    result = run_simulation(config)
    print(result.summary())

    outdir = args.outdir
    outdir.mkdir(parents=True, exist_ok=True)
    outputs: list[Path] = []
    if args.task in {"1", "all"}:
        path = outdir / "task1_fir_response.png"
        figure_fir_response(result, path)
        outputs.append(path)
    if args.task in {"2", "all"}:
        path = outdir / "task2_system_response.png"
        figure_system_response(result, path)
        outputs.append(path)
    if args.task in {"3", "all"}:
        path = outdir / "task3_scan_heatmap.png"
        figure_scan(result, path)
        outputs.append(path)

    print("\nSaved figures:")
    for path in outputs:
        print(f"  {path}")


if __name__ == "__main__":
    main()
