"""Figures for the three simulation tasks."""

from __future__ import annotations

from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt
import numpy as np
from matplotlib.colors import LinearSegmentedColormap
from scipy.signal import coherence, csd, welch

from scan import capon_scan_power, rectangular_grid, scan_power
from simulation import SimulationResult, fractional_shift, weight_smoothing_bins

# Validated reference palette (light surface), first three categorical slots.
SURFACE = "#ffffff"
INK = "#191919"
INK_2 = "#666666"
GRID = "#e7e7e7"
AXIS = "#c2c2c2"
BLUE = "#257de0"
ORANGE = "#f47230"
AQUA = "#00b894"
MUTED = "#b8b8b8"
BAND_WASH = "#f4f7fb"

# Sequential blue ramp (100 -> 700) from the reference palette.
SEQUENTIAL_BLUE = LinearSegmentedColormap.from_list(
    "beamedge_blue",
    ["#cce3fd", "#9dc8f7", "#6aabf1", "#338ced", "#2370cd", "#1757ac", "#0e3d7e"],
)


def _apply_style() -> None:
    plt.rcParams.update(
        {
            "figure.facecolor": SURFACE,
            "axes.facecolor": SURFACE,
            "savefig.facecolor": SURFACE,
            "axes.edgecolor": AXIS,
            "axes.labelcolor": INK_2,
            "axes.titlecolor": INK,
            "xtick.color": INK_2,
            "ytick.color": INK_2,
            "xtick.labelcolor": INK_2,
            "ytick.labelcolor": INK_2,
            "grid.color": GRID,
            "grid.linewidth": 0.6,
            "grid.linestyle": "-",
            "axes.grid": True,
            "axes.axisbelow": True,
            "axes.spines.top": False,
            "axes.spines.right": False,
            "legend.frameon": False,
            "legend.fontsize": 8.2,
            "font.family": "DejaVu Sans",
            "font.size": 9.2,
            "axes.titlesize": 10.2,
            "axes.labelsize": 9.2,
            "lines.linewidth": 1.35,
            "figure.dpi": 110,
            "savefig.dpi": 200,
        }
    )


def _panel_title(axis, text: str) -> None:
    axis.set_title(text, loc="left", pad=8, fontweight="bold")


def _shade_band(axis, band: tuple[float, float]) -> None:
    axis.axvspan(band[0], band[1], color=BAND_WASH, zorder=0, linewidth=0)


def _db(values: np.ndarray, floor: float = -90.0) -> np.ndarray:
    magnitude = np.maximum(np.abs(values), 10.0 ** (floor / 20.0))
    return 20.0 * np.log10(magnitude)


def _save(figure, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    figure.savefig(path, bbox_inches="tight")
    plt.close(figure)


def figure_fir_response(result: SimulationResult, path: Path) -> None:
    """Task 1: actual vs expected FIR response and their complex error."""
    _apply_style()
    bf = result.config.beamforming
    band = result.band_mask
    band_lo, band_hi = bf.work_band
    frequencies = result.frequencies
    error = result.fir_response - result.expected_response
    relative = (
        np.sqrt(np.mean(np.abs(error[:, band]) ** 2, axis=1))
        / np.maximum(np.sqrt(np.mean(np.abs(result.expected_response[:, band]) ** 2, axis=1)), 1e-30)
        * 100.0
    )
    selected = int(np.argmin(np.abs(relative - np.median(relative))))
    channel_name = result.array.channels[selected]

    figure = plt.figure(figsize=(12.2, 8.4), layout="constrained")
    grid = figure.add_gridspec(2, 2)

    # (a) magnitude
    ax = figure.add_subplot(grid[0, 0])
    _shade_band(ax, bf.work_band)
    ax.plot(
        frequencies,
        _db(result.expected_response[selected]),
        color=BLUE,
        linestyle="--",
        label="Expected (causal target)",
    )
    ax.plot(
        frequencies,
        _db(result.fir_response[selected]),
        color=ORANGE,
        label="Designed FIR",
    )
    ax.set_xlim(0.0, 4000.0)
    ax.set_ylim(-60.0, 5.0)
    ax.set_xlabel("Frequency (Hz)")
    ax.set_ylabel("Magnitude (dB)")
    ax.legend(loc="upper right")
    ax.grid(True)
    _panel_title(ax, f"(a) Per-channel response - {channel_name}")

    # (b) phase in the pass band
    ax = figure.add_subplot(grid[0, 1])
    _shade_band(ax, bf.work_band)
    in_band = (frequencies >= band_lo) & (frequencies <= band_hi)
    phase_expected = np.unwrap(np.angle(result.expected_response[selected, in_band]))
    phase_actual = np.unwrap(np.angle(result.fir_response[selected, in_band]))
    ax.plot(frequencies[in_band], np.degrees(phase_expected), color=BLUE, linestyle="--", label="Expected")
    ax.plot(frequencies[in_band], np.degrees(phase_actual), color=ORANGE, label="Designed FIR")
    ax.set_xlim(band_lo, band_hi)
    ax.set_xlabel("Frequency (Hz)")
    ax.set_ylabel("Unwrapped phase (deg)")
    ax.legend(loc="upper right")
    ax.grid(True)
    phase_error = np.degrees(np.angle(result.fir_response[selected, in_band] * np.conj(result.expected_response[selected, in_band])))
    _panel_title(ax, f"(b) Phase - RMS error {np.sqrt(np.mean(phase_error**2)):.2f} deg")

    # (c) complex error, all channels with the selected one emphasised
    ax = figure.add_subplot(grid[1, 0])
    _shade_band(ax, bf.work_band)
    for channel in range(error.shape[0]):
        ax.plot(
            frequencies,
            _db(error[channel]),
            color=MUTED,
            linewidth=0.6,
            alpha=0.55,
            label="All 16 banks" if channel == 0 else None,
        )
    ax.plot(frequencies, _db(error[selected]), color=BLUE, linewidth=1.4, label=f"{channel_name} (selected)")
    ax.set_xlim(0.0, 4000.0)
    ax.set_ylim(-80.0, 5.0)
    ax.set_xlabel("Frequency (Hz)")
    ax.set_ylabel("|H_FIR - H_expected| (dB)")
    ax.legend(loc="upper right")
    ax.grid(True)
    _panel_title(ax, "(c) Complex response error - all 16 banks")

    # (d) distribution of the per-bin relative error
    ax = figure.add_subplot(grid[1, 1])
    per_bin = (
        np.abs(error[:, band]) / np.maximum(np.abs(result.expected_response[:, band]), 1e-30) * 100.0
    ).ravel()
    per_bin = np.sort(per_bin)
    cumulative = np.arange(1, per_bin.size + 1) / per_bin.size * 100.0
    ax.plot(per_bin, cumulative, color=BLUE, linewidth=1.5)
    ax.set_xscale("log")
    ax.set_xlim(0.1, 1000.0)
    ax.set_ylim(0.0, 100.0)
    ax.set_xlabel("Relative error |H_FIR - H_expected| / |H_expected| (%, log scale)")
    ax.set_ylabel("Bins at or below (%)")
    ax.grid(True, which="major")
    ax.grid(False, which="minor")
    for percentile in (50.0, 90.0):
        value = float(np.percentile(per_bin, percentile))
        ax.plot([value], [percentile], marker="o", markersize=6, color=ORANGE,
                markeredgecolor=SURFACE, markeredgewidth=1.2, linestyle="none")
        ax.annotate(
            f"P{percentile:.0f} = {value:.1f}%",
            xy=(value, percentile),
            xytext=(6, -12 if percentile == 50.0 else 6),
            textcoords="offset points",
            fontsize=8.2,
            color=INK,
        )
    _panel_title(ax, "(d) Distribution of in-band complex error")

    figure.suptitle(
        f"FIR filter bank: designed vs expected response ({bf.algorithm.upper()}, "
        f"L = {bf.fir_length}, band {band_lo:.0f}-{band_hi:.0f} Hz)",
        x=0.01,
        ha="left",
        fontsize=12.5,
        color=INK,
    )
    _save(figure, path)


def figure_system_response(result: SimulationResult, path: Path) -> None:
    """Task 2: overall system response and output with/without beamforming."""
    _apply_style()
    bf = result.config.beamforming
    frequencies = result.frequencies
    segment = result.evaluation_slice
    fs = bf.fs
    scene = result.config.scene

    figure = plt.figure(figsize=(12.2, 8.6), layout="constrained")
    grid = figure.add_gridspec(2, 2)

    # (a) overall frequency response
    ax = figure.add_subplot(grid[0, 0])
    _shade_band(ax, bf.work_band)
    ax.plot(frequencies, _db(result.system_response), color=BLUE, label="Source -> beamformer output")
    ax.plot(frequencies, _db(result.interferer_response), color=AQUA, label="Noise sources -> beamformer output")
    ax.plot(frequencies, _db(result.reference_response), color=ORANGE, linestyle="--", label="Source -> single microphone")

    source_band = segment.start + int(0.2 * (segment.stop - segment.start))
    measurement_slice = slice(source_band, segment.stop)
    nperseg = min(8192, measurement_slice.stop - measurement_slice.start)
    measured_f, measured_csd = csd(
        result.field.source_signal[measurement_slice],
        result.output_source[measurement_slice],
        fs=fs,
        nperseg=nperseg,
        noverlap=nperseg // 2,
    )
    _, measured_psd = welch(
        result.field.source_signal[measurement_slice],
        fs=fs,
        nperseg=nperseg,
        noverlap=nperseg // 2,
    )
    measured_h1 = measured_csd / np.maximum(measured_psd, 1e-30)
    coherence_values = coherence(
        result.field.source_signal[measurement_slice],
        result.output_source[measurement_slice],
        fs=fs,
        nperseg=nperseg,
        noverlap=nperseg // 2,
    )[1]
    measured_ok = (coherence_values > 0.9) & (measured_f <= 4000.0)
    ax.plot(measured_f[measured_ok], _db(measured_h1[measured_ok]), color=BLUE, linewidth=0.8,
            linestyle=":", label="H1 estimate (source only)")

    ax.set_xlim(0.0, 4000.0)
    ax.set_ylim(-45.0, 5.0)
    ax.set_xlabel("Frequency (Hz)")
    ax.set_ylabel("Magnitude (dB)")
    ax.legend(loc="lower left")
    ax.grid(True)
    _panel_title(ax, "(a) Overall system frequency response")

    # (b) noise + interferer PSD with / without beamforming
    ax = figure.add_subplot(grid[0, 1])
    _shade_band(ax, bf.work_band)
    psd_nperseg = 8192
    reference_noise = result.field.noise_channels[result.field.reference_index, segment]
    reference_psd_f, reference_psd = welch(
        reference_noise, fs=fs, nperseg=psd_nperseg, noverlap=psd_nperseg // 2
    )
    output_psd_f, output_psd = welch(
        result.output_noise[segment], fs=fs, nperseg=psd_nperseg, noverlap=psd_nperseg // 2
    )
    ax.plot(reference_psd_f, 10.0 * np.log10(np.maximum(reference_psd, 1e-30)), color=ORANGE,
            label="Single microphone")
    ax.plot(output_psd_f, 10.0 * np.log10(np.maximum(output_psd, 1e-30)), color=BLUE,
            label="Beamformer output")
    ax.set_xlim(0.0, 4000.0)
    ax.set_ylim(-170.0, -30.0)
    ax.set_xlabel("Frequency (Hz)")
    ax.set_ylabel("Noise PSD (dB/Hz)")
    ax.legend(loc="upper right")
    ax.grid(True)
    _panel_title(ax, "(b) Noise sources + sensor-noise PSD (source removed)")

    # (c) aligned time-domain waveforms
    ax = figure.add_subplot(grid[1, 0])
    window_seconds = 0.015
    window_samples = int(window_seconds * fs)
    start = segment.start + (segment.stop - segment.start) // 2
    stop = start + window_samples
    time_ms = (np.arange(start, stop) - start) / fs * 1e3
    reference_aligned = fractional_shift(result.reference_signal, result.reference_delay_samples)[start:stop]
    output_aligned = fractional_shift(result.output, result.output_delay_samples)[start:stop]
    source_aligned = result.field.source_signal[start:stop]
    ax.plot(time_ms, source_aligned, color=INK, linewidth=0.9, linestyle="--", label="True source")
    ax.plot(
        time_ms,
        reference_aligned,
        color=ORANGE,
        linewidth=0.8,
        alpha=0.30,
        label="Single microphone",
    )
    ax.plot(time_ms, output_aligned, color=BLUE, linewidth=1.0, label="Beamformer output")
    ax.set_xlabel("Time (ms, aligned to the source)")
    ax.set_ylabel("Amplitude")
    ax.legend(loc="upper right")
    ax.grid(True)
    _panel_title(ax, "(c) Time domain: source vs beamformer vs single microphone")

    # (d) SNR comparison
    ax = figure.add_subplot(grid[1, 1])
    metrics = result.metrics()
    snr_values = [metrics["snr_reference_db"], metrics["snr_cbf_db"], metrics["snr_output_db"]]
    bars = ax.bar(
        [0, 1, 2],
        snr_values,
        color=[ORANGE, AQUA, BLUE],
        width=0.55,
        edgecolor=SURFACE,
        linewidth=2.0,
    )
    for bar, value in zip(bars, snr_values):
        ax.annotate(
            f"{value:+.1f} dB",
            xy=(bar.get_x() + bar.get_width() / 2.0, value),
            xytext=(0, 4),
            textcoords="offset points",
            ha="center",
            va="bottom",
            fontsize=9.0,
            color=INK,
        )
    ax.set_xticks([0, 1, 2], ["Single microphone", "CBF", bf.algorithm.upper()])
    ax.set_ylabel("In-band SNR (dB)")
    ax.set_ylim(min(0.0, min(snr_values) - 4.0), max(max(snr_values), 0.0) * 1.28 + 3.0)
    ax.grid(True, axis="y")
    ax.grid(False, axis="x")
    ax.set_title(
        f"(d) SNR gain {metrics['snr_gain_db']:+.1f} dB   |   "
        f"noise-source null {metrics['interferer_null_db']:+.1f} dB",
        loc="left",
        pad=8,
        fontweight="bold",
    )

    smoothing_bins = weight_smoothing_bins(result.config)
    figure.suptitle(
        "Beamformer output vs true source and single microphone "
        f"({bf.algorithm.upper()}, {smoothing_bins}-bin weight smoothing, "
        f"{bf.bandpass_transition_bins}-bin bandpass transition, "
        f"target {scene.source_alt:.0f}/{scene.source_az:.0f} deg)",
        x=0.01,
        ha="left",
        fontsize=12.0,
        color=INK,
    )
    _save(figure, path)


def figure_scan(
    result: SimulationResult,
    path: Path,
    alt_step: float = 1.0,
    az_step: float = 2.0,
) -> None:
    """Task 3: spatial scan on the xoy plane (orthographic hemisphere projection)."""
    _apply_style()
    bf = result.config.beamforming
    scene = result.config.scene
    alt, az, alt_grid, az_grid = rectangular_grid(alt_step=alt_step, az_step=az_step)
    if bf.scan_method == "capon":
        power = capon_scan_power(
            result.covariance,
            result.frequencies,
            result.array,
            alt,
            az,
            bf.work_band,
        )
        method_label = "Capon"
    else:
        power = scan_power(
            result.covariance,
            result.frequencies,
            result.array,
            alt,
            az,
            bf.work_band,
        )
        method_label = "CBF"
    power_normalized = power / np.max(power)
    power_grid = power_normalized.reshape(alt_grid.shape)
    peak = int(np.argmax(power))
    peak_alt, peak_az = alt[peak], az[peak]

    alt_values = alt_grid[:, 0]
    az_values = az_grid[0]
    alt_min = float(alt_values[0])
    az_extended = np.append(az_values, 180.0)
    power_extended = np.concatenate([power_grid, power_grid[:, :1]], axis=1)
    theta = np.deg2rad(np.broadcast_to(az_extended, power_extended.shape))
    radius = np.broadcast_to(np.cos(np.deg2rad(alt_values))[:, None], power_extended.shape)

    figure = plt.figure(figsize=(9.0, 8.8), layout="constrained")
    ax = figure.add_subplot(111, projection="polar")
    ax.set_theta_zero_location("N")
    ax.set_theta_direction(-1)
    ax.set_axisbelow(True)
    mesh = ax.pcolormesh(
        theta,
        radius,
        power_extended,
        cmap=SEQUENTIAL_BLUE,
        shading="auto",
        vmin=0.0,
        vmax=1.0,
        rasterized=True,
    )
    ax.set_ylim(0.0, np.cos(np.deg2rad(alt_min)))

    az_ticks = np.arange(0.0, 360.0, 45.0)
    az_labels = ["az 0", "45", "90", "135", "180", "-135", "-90", "-45"]
    ax.set_thetagrids(az_ticks, labels=az_labels)
    ax.tick_params(axis="x", colors=INK_2, labelsize=8.0)
    radial_ticks = [np.cos(np.deg2rad(60.0)), np.cos(np.deg2rad(30.0))]
    ax.set_yticks(radial_ticks)
    ax.set_yticklabels([])
    ax.tick_params(axis="y", colors=INK_2)
    ax.grid(color=GRID, linewidth=0.6)
    ax.spines["polar"].set_color(AXIS)
    label_bbox = dict(boxstyle="round,pad=0.16", facecolor=SURFACE, edgecolor="none", alpha=0.82)
    for ring_alt in (30.0, 60.0):
        ax.text(
            0.0,
            np.cos(np.deg2rad(ring_alt)),
            f"alt {ring_alt:.0f}",
            ha="center",
            va="center",
            fontsize=7.5,
            color=INK,
            bbox=label_bbox,
            zorder=4,
        )
    ax.text(
        0.0,
        0.0,
        "alt 90",
        ha="center",
        va="center",
        fontsize=7.5,
        color=INK,
        bbox=label_bbox,
        zorder=4,
    )

    def polar_point(alt_deg: float, az_deg: float) -> tuple[float, float]:
        return float(np.deg2rad(az_deg)), float(np.cos(np.deg2rad(alt_deg)))

    source_theta, source_radius = polar_point(scene.source_alt, scene.source_az)
    peak_theta, peak_radius = polar_point(peak_alt, peak_az)
    ax.plot(
        source_theta,
        source_radius,
        marker="*",
        markersize=14,
        markerfacecolor=ORANGE,
        markeredgecolor=SURFACE,
        markeredgewidth=1.5,
        linestyle="none",
        label="True source",
        zorder=5,
    )
    for index, (noise_alt, noise_az) in enumerate(
        zip(result.field.noise_source_alts, result.field.noise_source_azs)
    ):
        noise_theta, noise_radius = polar_point(float(noise_alt), float(noise_az))
        ax.plot(
            noise_theta,
            noise_radius,
            marker="^",
            markersize=10,
            markerfacecolor=AQUA,
            markeredgecolor=SURFACE,
            markeredgewidth=1.5,
            linestyle="none",
            label="Noise sources" if index == 0 else "_nolegend_",
            zorder=5,
        )
    ax.plot(
        peak_theta,
        peak_radius,
        marker="o",
        markersize=13,
        markerfacecolor="none",
        markeredgecolor=INK,
        markeredgewidth=1.1,
        linestyle="none",
        label="Scan peak",
        zorder=6,
    )
    ax.annotate(
        f"scan max: az {peak_az:.0f} deg, alt {peak_alt:.0f} deg",
        xy=(peak_theta, peak_radius),
        xytext=(14, -26),
        textcoords="offset points",
        fontsize=8.0,
        color=INK,
        bbox=dict(boxstyle="round,pad=0.25", facecolor=SURFACE, edgecolor="none", alpha=0.88),
        arrowprops=dict(arrowstyle="-", color=INK_2, linewidth=0.7, shrinkA=0, shrinkB=4),
        zorder=7,
    )
    ax.legend(
        loc="lower right",
        frameon=True,
        facecolor=SURFACE,
        edgecolor="none",
        framealpha=0.9,
    )
    colorbar = figure.colorbar(mesh, ax=ax, pad=0.02, shrink=0.86)
    colorbar.set_label(f"{method_label} power (linear, normalized to maximum)", color=INK_2)
    colorbar.ax.tick_params(colors=INK_2)
    colorbar.outline.set_edgecolor(AXIS)

    _panel_title(ax, f"{method_label} scan power (linear)")
    figure.suptitle(
        f"{method_label} spatial scan, xoy plane (M = {result.array.size}, "
        f"band {bf.work_band[0]:.0f}-{bf.work_band[1]:.0f} Hz, "
        f"alt >= {alt_min:.0f} deg; linear)",
        x=0.01,
        ha="left",
        fontsize=12.0,
        color=INK,
    )
    _save(figure, path)
