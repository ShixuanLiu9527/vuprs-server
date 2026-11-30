"""FIR filter-bank synthesis and the FPGA FIR-bank signal model.

Ports FIRCalculator::SolveCoeffUseExpectedFrequencyResponse() and the vfir
datapath.  The vfir core is causal: coefficient c[0] multiplies the newest
sample, c[L-1] the oldest sample, i.e.
    y[n] = sum_k c[k] * x[n-k]

The FPGA stores coefficients in Q31 and applies a Q16.16 scale factor of
``voltage_range * max|c|``; the two normalisations cancel exactly, so a
floating-point convolution is the same system up to quantisation noise.
"""

from __future__ import annotations

import numpy as np
from scipy.signal import freqz, lfilter

from dsp import apply_bandpass_window, complete_conjugate_symmetric, hann


def expected_fir_response(
    weights: np.ndarray,
    frequencies: np.ndarray,
    predelay_samples: np.ndarray,
    fs: float,
) -> np.ndarray:
    """Hd(m, f) = conj(w(m, f)) * exp(+j 2 pi f d_m / fs).

    This is the server's target response before the bandpass mask: the FIR
    must compensate the pre-delay d_m so that, together with the pre-delay,
    the desired source is steered coherently.
    """
    phase = np.exp(2j * np.pi * frequencies[None, :] * predelay_samples[:, None] / fs)
    response = np.conj(weights) * phase
    response[:, 0] = response[:, 0].real
    response[:, -1] = response[:, -1].real
    return response


def design_fir_bank(
    expected: np.ndarray,
    n_points: int,
    fir_length: int,
    band: tuple[float, float],
    fs: float,
    transition_bins: int = 10,
) -> tuple[np.ndarray, np.ndarray]:
    """Synthesise the M FIR banks; returns coefficients (M, L) and the masked target.

    Steps match the server one-for-one: bandpass mask -> Hermitian completion
    -> IFFT -> ifftshift -> centre L taps -> Hann window -> remove the mean.
    """
    target = expected.copy()
    apply_bandpass_window(
        target,
        band[0],
        band[1],
        fs,
        n_points,
        transition_width=transition_bins * fs / n_points,
    )

    m = target.shape[0]
    coefficients = np.empty((m, fir_length), dtype=float)
    start = (n_points - fir_length) // 2
    window = hann(fir_length)
    for channel in range(m):
        full = complete_conjugate_symmetric(target[channel])
        impulse = np.fft.ifft(full).real
        impulse = np.fft.ifftshift(impulse)
        taps = impulse[start : start + fir_length].copy()
        taps *= window
        taps -= taps.mean()  # the server removes the DC gain after windowing
        coefficients[channel] = taps
    return coefficients, target


def causal_linear_phase(frequencies: np.ndarray, fir_length: int, fs: float) -> np.ndarray:
    """Delay of the truncated causal FIR: the impulse response is centred at L/2."""
    return np.exp(-2j * np.pi * frequencies * (fir_length / 2.0) / fs)


def fir_frequency_response(
    coefficients: np.ndarray,
    frequencies: np.ndarray,
    fs: float,
) -> np.ndarray:
    """DTFT of every causal FIR bank on the requested frequency grid."""
    response = np.empty((coefficients.shape[0], frequencies.size), dtype=complex)
    for channel, taps in enumerate(coefficients):
        _, response[channel] = freqz(taps, worN=frequencies, fs=fs)
    return response


def apply_fir_bank(
    signals: np.ndarray,
    coefficients: np.ndarray,
    predelay_samples: np.ndarray,
) -> np.ndarray:
    """Hardware chain: integer pre-delay -> causal FIR (c[0] on the newest sample) -> sum."""
    if signals.shape[0] != coefficients.shape[0]:
        raise ValueError("Channel count mismatch")
    output = np.zeros(signals.shape[1], dtype=float)
    for channel, taps in enumerate(coefficients):
        delay = int(predelay_samples[channel])
        samples = signals[channel]
        if delay > 0:
            delayed = np.concatenate((np.zeros(delay), samples[:-delay]))
        else:
            delayed = samples
        output += lfilter(taps, [1.0], delayed)
    return output
