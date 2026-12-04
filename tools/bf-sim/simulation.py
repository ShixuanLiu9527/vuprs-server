"""End-to-end simulation of the server + FPGA beamforming chain."""

from __future__ import annotations

from dataclasses import dataclass, replace

import numpy as np
from scipy.ndimage import uniform_filter1d

from beamforming import calculate_weights, predelay_counts, work_bin_range
from config import BeamformingConfig, SimulationConfig
from dsp import CovarianceEstimator, frame_spectra, hamming, rfft_frequencies
from fir import (
    apply_fir_bank,
    causal_linear_phase,
    design_fir_bank,
    expected_fir_response,
    fir_frequency_response,
)
from mic_array import MicrophoneArray, load_array
from scene import SoundField, simulate_sound_field

_TINY = 1e-30


def weight_smoothing_bins(config: SimulationConfig) -> int:
    """Resolve the weight smoothing width in DFT bins.

    0 selects the nominal FIR resolution, N / L bins.
    """
    bf = config.beamforming
    if bf.weight_smoothing_bins == 0:
        return max(1, int(round(bf.frame_length / bf.fir_length)))
    return bf.weight_smoothing_bins


@dataclass(frozen=True)
class SimulationResult:
    config: SimulationConfig
    array: MicrophoneArray
    field: SoundField
    frequencies: np.ndarray
    covariance: np.ndarray
    update_count: int
    weights: np.ndarray
    predelay_samples: np.ndarray
    coefficients: np.ndarray
    target_response: np.ndarray       # bandpass-masked Hd (M, F)
    expected_response: np.ndarray     # target response including the causal FIR delay
    fir_response: np.ndarray          # actual DTFT of the coefficients
    system_response: np.ndarray       # source -> beamformer output (F,)
    interferer_response: np.ndarray   # interferer -> beamformer output (F,)
    reference_response: np.ndarray    # source -> reference microphone (F,)
    output_source: np.ndarray
    output_noise: np.ndarray
    output: np.ndarray
    cbf_output_source: np.ndarray
    cbf_output_noise: np.ndarray
    evaluation_slice: slice
    fallback_bins: int
    cbf_fallback_bins: int
    output_delay_samples: float
    reference_delay_samples: float

    @property
    def band_mask(self) -> np.ndarray:
        lo, hi = self.config.beamforming.work_band
        return (self.frequencies >= lo) & (self.frequencies <= hi)

    @property
    def reference_signal(self) -> np.ndarray:
        return self.field.reference_signal

    def metrics(self) -> dict[str, float]:
        band = self.band_mask
        error = self.fir_response - self.expected_response
        rms_error = np.sqrt(np.mean(np.abs(error[:, band]) ** 2, axis=1))
        rms_expected = np.sqrt(np.mean(np.abs(self.expected_response[:, band]) ** 2, axis=1))
        relative = rms_error / np.maximum(rms_expected, _TINY)
        global_relative = np.sqrt(np.mean(np.abs(error[:, band]) ** 2)) / np.sqrt(
            np.mean(np.abs(self.expected_response[:, band]) ** 2)
        )
        per_bin_relative = np.abs(error[:, band]) / np.maximum(
            np.abs(self.expected_response[:, band]), _TINY
        )

        segment = self.evaluation_slice
        reference_source = self.field.source_channels[self.field.reference_index, segment]
        reference_noise = self.field.noise_channels[self.field.reference_index, segment]
        snr_reference = 10.0 * np.log10(
            np.var(reference_source) / max(np.var(reference_noise), _TINY)
        )
        snr_output = 10.0 * np.log10(
            np.var(self.output_source[segment]) / max(np.var(self.output_noise[segment]), _TINY)
        )
        snr_cbf = 10.0 * np.log10(
            np.var(self.cbf_output_source[segment]) / max(np.var(self.cbf_output_noise[segment]), _TINY)
        )
        passband_gain_db = 20.0 * np.log10(
            np.sqrt(np.mean(np.abs(self.system_response[band]) ** 2))
        )
        interferer_null_db = 20.0 * np.log10(
            np.sqrt(np.mean(np.abs(self.interferer_response[band]) ** 2))
            / max(np.sqrt(np.mean(np.abs(self.system_response[band]) ** 2)), _TINY)
        )
        source_preservation_db = 20.0 * np.log10(
            np.sqrt(np.mean(self.output_source[segment] ** 2))
            / max(np.sqrt(np.mean(reference_source**2)), _TINY)
        )
        return {
            "fir_relative_error_median_pct": 100.0 * float(np.median(relative)),
            "fir_relative_error_max_pct": 100.0 * float(np.max(relative)),
            "fir_relative_error_global_pct": 100.0 * float(global_relative),
            "fir_relative_error_per_bin_median_pct": 100.0 * float(np.median(per_bin_relative)),
            "snr_reference_db": float(snr_reference),
            "snr_cbf_db": float(snr_cbf),
            "snr_output_db": float(snr_output),
            "snr_gain_db": float(snr_output - snr_reference),
            "passband_gain_db": float(passband_gain_db),
            "interferer_null_db": float(interferer_null_db),
            "source_preservation_db": float(source_preservation_db),
        }

    def summary(self) -> str:
        m = self.metrics()
        bf = self.config.beamforming
        scene = self.config.scene
        n_noise = self.field.noise_source_alts.size
        noise_dirs = ", ".join(
            f"{alt:.0f}/{az:.0f}"
            for alt, az in zip(self.field.noise_source_alts, self.field.noise_source_azs)
        )
        return "\n".join(
            [
                f"Array               : {self.array.size} elements, {bf.algorithm.upper()} weights",
                f"Sampling / frame     : fs = {bf.fs:.0f} Hz, N = {bf.frame_length}, "
                f"L = {bf.fir_length}, {bf.covariance_frames} frames",
                f"Work band            : {bf.work_band[0]:.0f} - {bf.work_band[1]:.0f} Hz",
                f"Bandpass transition  : {bf.bandpass_transition_bins} bins "
                f"({bf.bandpass_transition_bins * bf.fs / bf.frame_length:.0f} Hz)",
                f"DCRCB error radius   : {bf.dcrcb_error_radius*1e3:.3f} mm "
                f"(scene true max {scene.position_error_radius_m*1e3:.2f} mm)",
                f"Reference mic        : {self.array.channels[self.field.reference_index]}",
                f"Source               : alt {scene.source_alt:.1f} deg, az {scene.source_az:.1f} deg, "
                f"{scene.source_distance:.1f} m",
                f"Noise sources        : {n_noise} directional "
                f"({noise_dirs} deg alt/az)",
                f"Diffuse noise        : rms {scene.diffuse_noise_rms:.2f} "
                f"({scene.diffuse_wave_count} random waves)",
                f"Scene seed           : {scene.seed}",
                f"Predelay (samples)   : min {self.predelay_samples.min()}, max {self.predelay_samples.max()}",
                f"Adaptive fallback    : {self.fallback_bins} bins "
                f"(CBF fallback {self.cbf_fallback_bins})",
                f"Weight smoothing     : {weight_smoothing_bins(self.config)} bin(s) before FIR synthesis",
                f"FIR design error     : per-bank RMS median {m['fir_relative_error_median_pct']:.2f} %, "
                f"global {m['fir_relative_error_global_pct']:.2f} %, "
                f"per-bin median {m['fir_relative_error_per_bin_median_pct']:.2f} %",
                f"System passband gain : {m['passband_gain_db']:+.2f} dB",
                f"Noise-source null    : {m['interferer_null_db']:+.2f} dB (relative to source)",
                f"Source preservation  : {m['source_preservation_db']:+.2f} dB vs single microphone",
                f"SNR single mic       : {m['snr_reference_db']:+.2f} dB",
                f"SNR CBF              : {m['snr_cbf_db']:+.2f} dB",
                f"SNR beamformer       : {m['snr_output_db']:+.2f} dB",
                f"SNR gain             : {m['snr_gain_db']:+.2f} dB",
            ]
        )


def _smooth_weights(
    weights: np.ndarray, config: SimulationConfig, frequencies: np.ndarray
) -> np.ndarray:
    """Apply the server's N/L complex-weight moving average inside the work band."""
    bf = config.beamforming
    smoothing_bins = weight_smoothing_bins(config)
    if smoothing_bins <= 1:
        return weights
    work_lo, work_hi = work_bin_range(
        frequencies,
        bf.fs,
        bf.frame_length,
        bf.work_band,
        padding_bins=bf.bandpass_transition_bins,
    )
    bin_lo = max(1, work_lo)
    bin_hi = min(frequencies.size - 2, work_hi)
    weights[:, bin_lo : bin_hi + 1] = uniform_filter1d(
        weights[:, bin_lo : bin_hi + 1],
        size=smoothing_bins,
        axis=1,
        mode="nearest",
    )
    return weights


def _synthesize_fir(
    weights: np.ndarray,
    field: SoundField,
    frequencies: np.ndarray,
    predelay: np.ndarray,
    bf: BeamformingConfig,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """Design and apply one FIR bank; returns coefficients, target and outputs."""
    target = expected_fir_response(weights, frequencies, predelay, bf.fs)
    coefficients, target_response = design_fir_bank(
        target,
        bf.frame_length,
        bf.fir_length,
        bf.work_band,
        bf.fs,
        transition_bins=bf.bandpass_transition_bins,
    )
    output_source = apply_fir_bank(field.source_channels, coefficients, predelay)
    output_noise = apply_fir_bank(field.noise_channels, coefficients, predelay)
    return coefficients, target_response, output_source, output_noise


def run_simulation(config: SimulationConfig) -> SimulationResult:
    bf = config.beamforming
    array = load_array(config.array_config_path, bf.wave_velocity)
    field = simulate_sound_field(array, config.scene, bf)

    n_points = bf.frame_length
    frequencies = rfft_frequencies(n_points, bf.fs)
    window = hamming(n_points)
    estimator = CovarianceEstimator(
        element_count=array.size,
        frequency_count=frequencies.size,
        window=bf.covariance_window,
        adjacent_frequency_average=bf.adjacent_frequency_average,
    )
    for frame_index in range(bf.covariance_frames):
        start = frame_index * n_points
        stop = start + n_points
        frame = field.source_channels[:, start:stop] + field.noise_channels[:, start:stop]
        estimator.update(frame_spectra(frame, window))

    steering = array.steering(config.scene.source_alt, config.scene.source_az, frequencies)
    weight_array = replace(array, max_position_error=bf.dcrcb_error_radius)
    weights, fallback_bins, cbf_fallback_bins = calculate_weights(
        covariance=estimator.estimate,
        steering=steering,
        frequencies=frequencies,
        microphone_array=weight_array,
        fs=bf.fs,
        n_points=n_points,
        work_band=bf.work_band,
        algorithm=bf.algorithm,
        update_count=estimator.update_count,
        dcrcb_fallback=bf.dcrcb_fallback,
        padding_bins=bf.bandpass_transition_bins,
    )
    weights = _smooth_weights(weights, config, frequencies)

    predelay = predelay_counts(
        array, config.scene.source_alt, config.scene.source_az, bf.fs, bf.fir_length
    )
    coefficients, target_response, output_source, output_noise = _synthesize_fir(
        weights, field, frequencies, predelay, bf
    )
    fir_response = fir_frequency_response(coefficients, frequencies, bf.fs)
    expected_response = target_response * causal_linear_phase(
        frequencies, bf.fir_length, bf.fs
    )
    output = output_source + output_noise

    cbf_weights, _, _ = calculate_weights(
        covariance=estimator.estimate,
        steering=steering,
        frequencies=frequencies,
        microphone_array=weight_array,
        fs=bf.fs,
        n_points=n_points,
        work_band=bf.work_band,
        algorithm="cbf",
        update_count=estimator.update_count,
        dcrcb_fallback=bf.dcrcb_fallback,
        padding_bins=bf.bandpass_transition_bins,
    )
    cbf_weights = _smooth_weights(cbf_weights, config, frequencies)
    _, _, cbf_output_source, cbf_output_noise = _synthesize_fir(
        cbf_weights, field, frequencies, predelay, bf
    )

    predelay_phase = np.exp(
        -2j * np.pi * frequencies[None, :] * predelay[:, None] / bf.fs
    )
    source_phase = np.exp(
        -2j * np.pi * frequencies[None, :] * field.source_delays[:, None]
    )
    noise_source_phase = np.exp(
        -2j * np.pi * frequencies[None, None, :] * field.noise_source_delays[:, :, None]
    )
    system_response = np.sum(fir_response * predelay_phase * source_phase, axis=0)
    noise_source_response = np.sum(
        fir_response[None, :, :] * predelay_phase[None, :, :] * noise_source_phase, axis=1
    )
    interferer_response = np.sqrt(np.mean(np.abs(noise_source_response) ** 2, axis=0))

    reference_index = field.reference_index
    reference_response = field.source_amplitudes[reference_index] * np.exp(
        -2j * np.pi * frequencies * field.source_delays[reference_index]
    )

    covariance_samples = bf.covariance_frames * n_points
    total_samples = field.source_channels.shape[1]
    evaluation_slice = slice(covariance_samples, total_samples)

    ts = 1.0 / bf.fs
    reference_delay_samples = field.source_delays[reference_index] / ts
    # The pre-delay and steering phases are compensated by the weights/FIR target;
    # the common source-to-output delay is the causal FIR group delay L/2.
    output_delay_samples = bf.fir_length / 2.0

    return SimulationResult(
        config=config,
        array=array,
        field=field,
        frequencies=frequencies,
        covariance=estimator.estimate,
        update_count=estimator.update_count,
        weights=weights,
        predelay_samples=predelay,
        coefficients=coefficients,
        target_response=target_response,
        expected_response=expected_response,
        fir_response=fir_response,
        system_response=system_response,
        interferer_response=interferer_response,
        reference_response=reference_response,
        output_source=output_source,
        output_noise=output_noise,
        output=output,
        cbf_output_source=cbf_output_source,
        cbf_output_noise=cbf_output_noise,
        evaluation_slice=evaluation_slice,
        fallback_bins=fallback_bins,
        cbf_fallback_bins=cbf_fallback_bins,
        output_delay_samples=output_delay_samples,
        reference_delay_samples=reference_delay_samples,
    )


def fractional_shift(signal: np.ndarray, delay_samples: float) -> np.ndarray:
    """Return signal[n + delay] (a constant fractional delay/advance)."""
    index = np.arange(signal.size, dtype=float)
    return np.interp(index + delay_samples, index, signal, left=0.0, right=0.0)
