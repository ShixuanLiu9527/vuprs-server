"""DSP primitives ported from algo/dsp/dsp.cpp and algo/bf/bf_engine.cpp."""

from __future__ import annotations

import numpy as np


def hamming(n: int) -> np.ndarray:
    """Symmetric Hamming window exactly as beamedge::GetWindow(SIG_WINDOW__HAMMING)."""
    i = np.arange(n, dtype=float)
    alpha0 = 25.0 / 46.0
    alpha1 = 1.0 - alpha0
    return alpha0 - alpha1 * np.cos(2.0 * np.pi * i / (n - 1))


def hann(n: int) -> np.ndarray:
    """Symmetric Hann window exactly as beamedge::GetWindow(SIG_WINDOW__HANN)."""
    i = np.arange(n, dtype=float)
    return 0.5 * (1.0 - np.cos(2.0 * np.pi * i / (n - 1)))


def rfft_frequencies(n_points: int, fs: float) -> np.ndarray:
    """Positive-frequency bins [0, fs/N, ..., fs/2] (N/2 + 1 bins)."""
    return np.fft.rfftfreq(n_points, d=1.0 / fs)


def apply_bandpass_window(
    spectrum: np.ndarray,
    f_low: float,
    f_high: float,
    fs: float,
    n_points: int,
    transition_width: float | None = None,
) -> None:
    """In-place bandpass shaping, ported from beamedge::ApplyBandpassWindow().

    ``spectrum`` is (M, N/2+1); bin 0 is left untouched, the Nyquist bin is
    forced real, and raised-cosine transitions of 10 DFT bins are used by default.
    """
    bins = spectrum.shape[-1]
    if bins <= 1:
        return
    df = fs / float(n_points)
    width = 10.0 * df if transition_width is None else transition_width
    if f_low - width < 0.0:
        width = f_low
    if f_high + width > fs / 2.0:
        width = fs / 2.0 - f_high
    width = max(width, 1e-12)

    f = np.arange(bins, dtype=float) * df
    gain = np.zeros(bins, dtype=float)
    gain[(f >= f_low) & (f <= f_high)] = 1.0
    lower = (f >= f_low - width) & (f < f_low)
    gain[lower] = 0.5 * (1.0 - np.cos(np.pi * (f[lower] - (f_low - width)) / width))
    upper = (f > f_high) & (f <= f_high + width)
    gain[upper] = 0.5 * (1.0 + np.cos(np.pi * (f[upper] - f_high) / width))
    gain[0] = 1.0  # the reference loop starts at k = 1

    spectrum *= gain[None, :]
    spectrum[..., -1].imag = 0.0


def complete_conjugate_symmetric(half: np.ndarray) -> np.ndarray:
    """Expand an (M, N/2+1) half spectrum to an (M, N) Hermitian spectrum."""
    if half.ndim == 1:
        half = half[None, :]
        squeeze = True
    else:
        squeeze = False
    m, bins = half.shape
    n_points = 2 * (bins - 1)
    full = np.zeros((m, n_points), dtype=complex)
    full[:, :bins] = half
    negative = np.arange(1, bins - 1)
    full[:, n_points - negative] = np.conj(half[:, negative])
    full[:, 0] = half[:, 0].real
    full[:, bins - 1] = half[:, bins - 1].real
    return full[0] if squeeze else full


def frame_spectra(frame: np.ndarray, window: np.ndarray) -> np.ndarray:
    """Remove the frame mean, apply the window and return the (M, N/2+1) FFT."""
    centred = frame - frame.mean(axis=1, keepdims=True)
    return np.fft.rfft(centred * window[None, :], axis=1)


class CovarianceEstimator:
    """Exponential covariance estimator from BeamFormingEngine::UpdateCovarianceMatrix().

    The covariance of every frequency bin is smoothed over time with the EWMA
    factor ``2 / (window + 1)`` and over three adjacent frequency bins with
    ``0.1 / 0.8 / 0.1`` weights (bins 0, 1 and the Nyquist bin are not smoothed).
    """

    def __init__(
        self,
        element_count: int,
        frequency_count: int,
        window: float = 30.0,
        adjacent_frequency_average: float = 0.8,
    ) -> None:
        if window < 1.0 or not 0.0 <= adjacent_frequency_average < 1.0:
            raise ValueError("Invalid covariance fitting parameters")
        self.alpha = 2.0 / (window + 1.0)
        self.alpha_adjacent = adjacent_frequency_average
        self.alpha_adjacent_side = 0.5 * (1.0 - adjacent_frequency_average)
        self.element_count = element_count
        self.frequency_count = frequency_count
        self.mean: np.ndarray | None = None
        self.estimate: np.ndarray | None = None
        self.update_count = 0

    def update(self, spectra: np.ndarray) -> None:
        """Accumulate one snapshot matrix of shape (M, F)."""
        if spectra.shape != (self.element_count, self.frequency_count):
            raise ValueError("Snapshot shape does not match the estimator")
        x = spectra.T  # (F, M)
        snapshot = x[:, :, None] * np.conj(x)[:, None, :]  # x_f x_f^H

        if self.mean is None:
            self.mean = snapshot
        else:
            self.mean = (1.0 - self.alpha) * self.mean + self.alpha * snapshot

        estimate = self.mean.copy()
        if self.frequency_count > 3:
            estimate[2:-1] = (
                self.alpha_adjacent_side * self.mean[1:-2]
                + self.alpha_adjacent * self.mean[2:-1]
                + self.alpha_adjacent_side * self.mean[3:]
            )
        estimate[0] = self.mean[0]
        estimate[1] = self.mean[1]
        estimate[-1] = self.mean[-1]
        self.estimate = estimate
        self.update_count = min(self.update_count + 1, self.element_count)
