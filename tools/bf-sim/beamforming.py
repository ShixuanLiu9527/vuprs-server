"""Beamforming algorithms and time-delay helpers.

CBF, MVDR and DCRCB are direct ports of algo/bf/bf_algo.cpp.  The weight
bookkeeping (DC/Nyquist bins, work band with the 40-bin FIR transition padding,
rank guard on the number of covariance updates) is a direct port of
BeamFormingEngine::CalculateBeamforming().
"""

from __future__ import annotations

import numpy as np

from mic_array import MicrophoneArray


def cbf_weights(steering: np.ndarray) -> np.ndarray:
    """w = ps / M."""
    return steering / steering.shape[0]


def diagonal_loading(eigenvalues: np.ndarray) -> float:
    """load = max(0, lambda_max / 1e3 - lambda_min)."""
    return max(0.0, float(eigenvalues[-1]) / 1e3 - float(eigenvalues[0]))


def mvdr_weights(steering: np.ndarray, covariance: np.ndarray) -> np.ndarray:
    """w = (R + load I)^-1 ps / (ps^H (R + load I)^-1 ps).

    The diagonal loading caps cond(R) at 1e3, matching
    beamedge::MVDRWithDiagonalLoading().
    """
    covariance = 0.5 * (covariance + covariance.conj().T)
    eigenvalues, eigenvectors = np.linalg.eigh(covariance)
    loading = diagonal_loading(eigenvalues)
    loaded = eigenvalues + loading
    if not np.all(np.isfinite(loaded)) or np.any(loaded <= 0.0):
        raise RuntimeError("MVDR: invalid loaded eigenvalues")
    inv_loaded = 1.0 / loaded
    z = eigenvectors.conj().T @ steering
    numerator = eigenvectors @ (inv_loaded * z)
    denominator = float(np.vdot(z, inv_loaded * z).real)
    if not np.isfinite(denominator) or abs(denominator) <= 0.0:
        raise RuntimeError("MVDR: invalid weight denominator")
    return numerator / denominator


def _bisection(func, region_lo: float, region_hi: float, tol: float = 1e-10, max_iter: int = 2000) -> float:
    """Port of beamedge::BisectionIteration1D() with the DCRCB defaults."""
    left, right = float(region_lo), float(region_hi)
    with np.errstate(divide="ignore", invalid="ignore", over="ignore"):
        f_left, f_right = func(left), func(right)
        if not np.isfinite(f_left):
            left = float(np.nextafter(left, right))
            f_left = func(left)
        if not np.isfinite(f_right):
            right = float(np.nextafter(right, left))
            f_right = func(right)

    if f_left * f_right > 0.0:
        if abs(f_left) < tol:
            return left
        if abs(f_right) < tol:
            return right
        raise RuntimeError("DCRCB: no zero in the lambda interval")

    for _ in range(max_iter):
        mid = 0.5 * (left + right)
        with np.errstate(divide="ignore", invalid="ignore", over="ignore"):
            f_mid = func(mid)
        if abs(f_mid) < tol:
            return mid
        if f_left * f_mid < 0.0:
            right, f_right = mid, f_mid
        elif f_mid * f_right < 0.0:
            left, f_left = mid, f_mid
        else:
            break
        if abs(left - right) < tol:
            return mid
    raise RuntimeError("DCRCB: bisection did not converge")


def dcrcb_weights(
    steering: np.ndarray,
    covariance: np.ndarray,
    frequency: float,
    microphone_array: MicrophoneArray,
) -> np.ndarray:
    """Diagonal-loading robust Capon beamformer (BF_DCRCB::CalculateOneFrequency)."""
    m = steering.shape[0]
    time_delay_error = microphone_array.max_position_error / microphone_array.wave_velocity
    s = np.sin(np.pi * frequency * time_delay_error)
    e0 = 4.0 * m * s * s
    denominator = m - e0 / 2.0
    if denominator <= 0.0:
        raise RuntimeError("DCRCB: invalid steering error radius")

    rho = m / (denominator * denominator)
    sqrt_m_rho = np.sqrt(m * rho)
    covariance = 0.5 * (covariance + covariance.conj().T)
    gamma, eigenvectors = np.linalg.eigh(covariance)
    min_eig, max_eig = float(gamma[0]), float(gamma[-1])
    if not np.isfinite(min_eig) or not np.isfinite(max_eig) or min_eig <= 0.0:
        raise RuntimeError("DCRCB: covariance is not positive definite")

    zs = eigenvectors.conj().T @ steering
    zs2 = np.abs(zs) ** 2
    inv_gamma = 1.0 / gamma

    def func_lambda(value: float) -> float:
        p = 1.0 / (inv_gamma + value)
        s1 = float(zs2 @ p)
        s2 = float(zs2 @ (p * p))
        return s2 / (s1 * s1) - rho

    region_lo = -1.0 / max_eig
    region_hi = ((1.0 / min_eig) - sqrt_m_rho / max_eig) / (sqrt_m_rho - 1.0)
    region_lo = float(np.nextafter(region_lo, region_hi))
    if not (np.isfinite(region_lo) and np.isfinite(region_hi) and region_hi > region_lo):
        raise RuntimeError("DCRCB: invalid lambda region")

    lam = _bisection(func_lambda, region_lo, region_hi)

    with np.errstate(divide="ignore", invalid="ignore", over="ignore"):
        loading = (inv_gamma + lam).astype(complex)
        if np.any(loading == 0.0):
            raise RuntimeError("DCRCB: singular loading")
        inv_gamma_lambda = 1.0 / loading
    tmp = (eigenvectors.conj().T @ steering) * inv_gamma_lambda
    inv_r_lambda_inv_ps = eigenvectors @ tmp
    ps_hat_denominator = float(np.vdot(steering, inv_r_lambda_inv_ps).real)
    if abs(ps_hat_denominator) <= 0.0:
        raise RuntimeError("DCRCB: invalid ps_hat denominator")
    ps_hat = inv_r_lambda_inv_ps * (denominator / ps_hat_denominator)

    tmp_w = (eigenvectors.conj().T @ ps_hat) * inv_gamma
    inv_r_ps_hat = eigenvectors @ tmp_w
    w_denominator = float(np.vdot(ps_hat, inv_r_ps_hat).real)
    if abs(w_denominator) <= 0.0:
        raise RuntimeError("DCRCB: invalid weight denominator")
    return inv_r_ps_hat / w_denominator


def work_bin_range(
    frequencies: np.ndarray,
    fs: float,
    n_points: int,
    work_band: tuple[float, float],
    padding_bins: int = 40,
) -> tuple[int, int]:
    """BeamFormingEngine::UpdateWorkBinRange() with a configurable padding."""
    df = fs / float(n_points)
    pad = float(padding_bins) * df
    f_lo = max(0.0, work_band[0] - pad) if work_band[0] > 0.0 else 0.0
    f_hi = min(fs / 2.0, work_band[1] + pad) if work_band[1] > 0.0 else fs / 2.0
    lo = int(np.searchsorted(frequencies, f_lo, side="left"))
    hi = int(np.searchsorted(frequencies, f_hi, side="right")) - 1
    lo = min(max(lo, 0), frequencies.size - 1)
    hi = min(max(hi, 0), frequencies.size - 1)
    if hi < lo:
        lo, hi = 0, frequencies.size - 1
    return lo, hi


def calculate_weights(
    covariance: np.ndarray,
    steering: np.ndarray,
    frequencies: np.ndarray,
    microphone_array: MicrophoneArray,
    fs: float,
    n_points: int,
    work_band: tuple[float, float],
    algorithm: str,
    update_count: int,
    dcrcb_fallback: str = "mvdr",
    padding_bins: int = 40,
) -> tuple[np.ndarray, int, int]:
    """Build the M x F weight matrix following BeamFormingEngine::CalculateBeamforming().

    Returns the weight matrix, the number of bins where the requested adaptive
    algorithm failed, and the number of those bins that had to fall back all the
    way to CBF.  A failing DCRCB bin falls back to MVDR (or CBF if
    ``dcrcb_fallback == "cbf"`` or the MVDR solve also fails).
    """
    m, bins = steering.shape
    weights = np.zeros((m, bins), dtype=complex)

    # DC is zeroed; Nyquist uses the real part of the CBF steering vector.
    weights[:, 0] = 0.0
    weights[:, -1] = cbf_weights(steering[:, -1]).real

    work_lo, work_hi = work_bin_range(
        frequencies, fs, n_points, work_band, padding_bins=padding_bins
    )
    bin_lo = max(1, work_lo)
    bin_hi = min(bins - 2, work_hi)
    if bin_hi < bin_lo:
        bin_lo, bin_hi = 1, bins - 2
    if bin_hi < bin_lo:
        return weights, 0, 0

    # Rank guard: fewer than M covariance updates -> plain CBF.
    if update_count < m:
        weights[:, bin_lo : bin_hi + 1] = cbf_weights(steering[:, bin_lo : bin_hi + 1])
        return weights, 0, 0

    fallback_count = 0
    cbf_fallback_count = 0
    for index in range(bin_lo, bin_hi + 1):
        ps = steering[:, index]
        try:
            if algorithm == "cbf":
                w = cbf_weights(ps)
            elif algorithm == "mvdr":
                w = mvdr_weights(ps, covariance[index])
            else:
                w = dcrcb_weights(ps, covariance[index], float(frequencies[index]), microphone_array)
        except (np.linalg.LinAlgError, RuntimeError, FloatingPointError):
            fallback_count += 1
            if algorithm == "dcrcb" and dcrcb_fallback == "mvdr":
                try:
                    w = mvdr_weights(ps, covariance[index])
                except (np.linalg.LinAlgError, RuntimeError, FloatingPointError):
                    w = cbf_weights(ps)
                    cbf_fallback_count += 1
            else:
                w = cbf_weights(ps)
                cbf_fallback_count += 1
        weights[:, index] = w
    return weights, fallback_count, cbf_fallback_count


def _round_half_away(values: np.ndarray) -> np.ndarray:
    """C++ std::round: half away from zero."""
    values = np.asarray(values, dtype=float)
    return np.where(values >= 0.0, np.floor(values + 0.5), np.ceil(values - 0.5))


def predelay_counts(
    microphone_array: MicrophoneArray,
    alt: float,
    az: float,
    fs: float,
    fir_length: int,
) -> np.ndarray:
    """Integer-sample pre-delays from BeamFormingEngine::UpdateAndGetElementPredelay().

    The FIR group delay is included, the result is normalised so its minimum is
    zero (the hardware can only delay), and the values are the number of samples
    each channel is delayed before the FIR bank.
    """
    ts = 1.0 / fs
    group_delay = (fir_length - 1.0) / 2.0
    time_delay_count = microphone_array.delays(alt, az).reshape(-1) / ts
    counts = -_round_half_away(time_delay_count + group_delay)
    counts = counts - counts.min()
    return counts.astype(np.int64)
