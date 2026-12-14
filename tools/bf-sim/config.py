"""Simulation configuration.

Defaults mirror the board-side server configuration:
    configs/hybrid_default_config.json  (fs, band, covariance fitting)
    configs/fir_config.json            (FIR length)
    config.h                           (defaults) / array_config.json (geometry)
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parent.parent.parent
DEFAULT_ARRAY_CONFIG = REPO_ROOT / "configs" / "array_config.json"
DEFAULT_HYBRID_CONFIG = REPO_ROOT / "configs" / "hybrid_default_config.json"
DEFAULT_FIR_CONFIG = REPO_ROOT / "configs" / "fir_config.json"
DEFAULT_FIGURE_DIR = Path(__file__).resolve().parent / "figures"


@dataclass(frozen=True)
class BeamformingConfig:
    """Signal-chain parameters (server side defaults)."""

    fs: float = 50_000.0
    frame_length: int = 8192                 # dma__buffer_points
    covariance_frames: int = 48              # frames accumulated before weights are used
    fir_length: int = 256                    # configs/fir_config.json
    work_band: tuple[float, float] = (500.0, 3000.0)
    wave_velocity: float = 346.0
    covariance_window: float = 30.0          # bf_cov_snapshots_window_size
    adjacent_frequency_average: float = 0.8  # bf_cov_freq_average_index
    algorithm: str = "dcrcb"                 # server default: DCRCB
    dcrcb_error_radius: float = 0.002        # DCRCB steering-error radius (worst-case 2 mm)
    dcrcb_fallback: str = "mvdr"             # fallback when the DCRCB equation has no root
    weight_smoothing_bins: int = 0           # 0 = auto N/L, 1 = off, >1 explicit bins
    bandpass_transition_bins: int = 40       # raised-cosine transition width of the FIR target
    scan_method: str = "capon"               # "capon" (MVDR spectrum) or "cbf"
    evaluation_seconds: float = 2.0          # steady-state segment used for output plots

    def __post_init__(self) -> None:
        if self.algorithm not in {"cbf", "mvdr", "dcrcb"}:
            raise ValueError(f"Unknown beamformer: {self.algorithm}")
        if self.dcrcb_fallback not in {"mvdr", "cbf"}:
            raise ValueError("dcrcb_fallback must be 'mvdr' or 'cbf'")
        if not 0.0 < self.work_band[0] < self.work_band[1] < self.fs / 2.0:
            raise ValueError("work_band must satisfy 0 < lo < hi < fs/2")
        if self.frame_length % 2 or self.fir_length % 2:
            raise ValueError("The reference implementation assumes even frame and FIR lengths")
        if not 16 <= self.fir_length <= 512:
            raise ValueError("vfir supports FIR lengths in [16, 512]")
        if self.dcrcb_error_radius <= 0.0:
            raise ValueError("dcrcb_error_radius must be positive")
        if self.weight_smoothing_bins < 0:
            raise ValueError("weight_smoothing_bins must be >= 0")
        if self.bandpass_transition_bins < 1:
            raise ValueError("bandpass_transition_bins must be >= 1")
        if self.scan_method not in {"capon", "cbf"}:
            raise ValueError("scan_method must be 'capon' or 'cbf'")


@dataclass(frozen=True)
class SceneConfig:
    """Virtual 3-D sound field."""

    source_alt: float = 40.0
    source_az: float = 30.0
    source_distance: float = 10.0            # far enough for a (near) plane wave
    source_band_rms: float = 0.80            # broadband part of the desired source
    source_tones: tuple[tuple[float, float], ...] = (
        (800.0, 0.25),
        (1600.0, 0.25),
        (2600.0, 0.25),
    )                                         # (Hz, peak amplitude)
    interferer_alt: float = 25.0              # first directional noise source
    interferer_az: float = -110.0
    interferer_distance: float = 10.0
    interferer_count: int = 3                 # directional noise sources in total
    interferer_rms: float = 0.30              # per directional noise source
    diffuse_noise_rms: float = 0.15           # total RMS of the diffuse (spatially random) field
    diffuse_wave_count: int = 8               # random plane waves used to synthesise it
    sensor_noise_rms: float = 0.20            # independent at every microphone
    noise_band: tuple[float, float] = (400.0, 3200.0)
    position_error_radius_m: float = 0.002    # actual maximum element position error (m)
    seed: int = 20261130

    def __post_init__(self) -> None:
        if self.interferer_count < 1:
            raise ValueError("interferer_count must be >= 1")
        if self.interferer_rms < 0.0:
            raise ValueError("interferer_rms must be non-negative")
        if self.diffuse_noise_rms < 0.0:
            raise ValueError("diffuse_noise_rms must be non-negative")
        if self.diffuse_wave_count < 1:
            raise ValueError("diffuse_wave_count must be >= 1")


@dataclass(frozen=True)
class SimulationConfig:
    beamforming: BeamformingConfig = field(default_factory=BeamformingConfig)
    scene: SceneConfig = field(default_factory=SceneConfig)
    array_config_path: Path = DEFAULT_ARRAY_CONFIG


def _config_value(document: dict, key: str) -> str:
    return str(document[key]["value"])


def load_simulation_config(
    array_config_path: Path = DEFAULT_ARRAY_CONFIG,
    hybrid_config_path: Path = DEFAULT_HYBRID_CONFIG,
    fir_config_path: Path = DEFAULT_FIR_CONFIG,
    algorithm: str = "dcrcb",
) -> SimulationConfig:
    """Build the simulation chain from the board-side JSON configuration."""
    hybrid = json.loads(hybrid_config_path.read_text(encoding="utf-8"))
    fir = json.loads(fir_config_path.read_text(encoding="utf-8"))

    fir_length = int(fir["length"])
    if fir_length < int(fir["minimum-length"]) or fir_length > 512:
        raise ValueError("fir_config.json length is outside the supported range")
    if fir_length & (fir_length - 1):
        raise ValueError("fir_config.json length must be a power of two")

    beamforming = BeamformingConfig(
        fs=float(_config_value(hybrid, "fs")),
        frame_length=int(float(_config_value(hybrid, "dma__buffer_points"))),
        fir_length=fir_length,
        work_band=(
            float(_config_value(hybrid, "bf_freq__lo")),
            float(_config_value(hybrid, "bf_freq__hi")),
        ),
        wave_velocity=float(_config_value(hybrid, "bf_wave_velocity")),
        covariance_window=float(_config_value(hybrid, "bf_cov_snapshots_window_size")),
        adjacent_frequency_average=float(_config_value(hybrid, "bf_cov_freq_average_index")),
        algorithm=algorithm,
    )
    return SimulationConfig(
        beamforming=beamforming,
        scene=SceneConfig(),
        array_config_path=array_config_path,
    )
