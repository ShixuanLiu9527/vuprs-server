"""Spatial scan estimators.

``scan_power`` ports the server's CBF power map
(BeamFormingEngine::ScanForPositionPower).  ``capon_scan_power`` is the
higher-resolution Capon (MVDR) spatial spectrum.  Both use the same steering
delay convention as the beamformer, tau = -(p . u) / c, so the maps peak at the
true source direction.
"""

from __future__ import annotations

import numpy as np

from beamforming import diagonal_loading
from mic_array import MicrophoneArray


def scan_bin_range(
    frequencies: np.ndarray,
    band: tuple[float, float],
) -> tuple[int, int]:
    """In-band closed interval used by SnapshotScanCovariance()."""
    lo = int(np.searchsorted(frequencies, band[0], side="left"))
    hi = int(np.searchsorted(frequencies, band[1], side="right")) - 1
    lo = min(max(lo, 0), frequencies.size - 1)
    hi = min(max(hi, 0), frequencies.size - 1)
    if hi < lo:
        return 0, frequencies.size - 1
    return lo, hi


def scan_power(
    covariance: np.ndarray,
    frequencies: np.ndarray,
    microphone_array: MicrophoneArray,
    alt_deg: np.ndarray,
    az_deg: np.ndarray,
    band: tuple[float, float],
) -> np.ndarray:
    """CBF power for every scan direction, summed over the in-band bins.

    power(s) = sum_f W(f, s)^H R_f W(f, s) / M^2,   W = exp(-j 2 pi f tau_s).
    """
    unit = microphone_array.unit_vectors(alt_deg, az_deg)  # (K, 3)
    unit = np.atleast_2d(unit)
    tau = -(microphone_array.positions @ unit.T) / microphone_array.wave_velocity  # (M, K)

    lo, hi = scan_bin_range(frequencies, band)
    power = np.zeros(tau.shape[1], dtype=float)
    for index in range(lo, hi + 1):
        weights = np.exp(-2j * np.pi * frequencies[index] * tau)  # (M, K)
        weighted = covariance[index] @ weights
        power += np.einsum("mk,mk->k", np.conj(weights), weighted).real
    return power / float(microphone_array.size**2)


def capon_scan_power(
    covariance: np.ndarray,
    frequencies: np.ndarray,
    microphone_array: MicrophoneArray,
    alt_deg: np.ndarray,
    az_deg: np.ndarray,
    band: tuple[float, float],
) -> np.ndarray:
    """Capon (MVDR) spatial spectrum with diagonal loading.

    power(s) = sum_f 1 / (a(f, s)^H (R_f + load I)^-1 a(f, s)).
    A bin whose loaded inverse or denominator is invalid falls back to the CBF
    power for that bin, matching the server scan.
    """
    unit = microphone_array.unit_vectors(alt_deg, az_deg)  # (K, 3)
    unit = np.atleast_2d(unit)
    tau = -(microphone_array.positions @ unit.T) / microphone_array.wave_velocity  # (M, K)
    m = microphone_array.size

    lo, hi = scan_bin_range(frequencies, band)
    power = np.zeros(tau.shape[1], dtype=float)
    for index in range(lo, hi + 1):
        covariance_hermitian = 0.5 * (covariance[index] + covariance[index].conj().T)
        weights = np.exp(-2j * np.pi * frequencies[index] * tau)  # (M, K)
        inverse = None
        try:
            loading = diagonal_loading(np.linalg.eigvalsh(covariance_hermitian))
            inverse = np.linalg.inv(covariance_hermitian + loading * np.eye(m))
            if not np.all(np.isfinite(inverse)):
                inverse = None
        except np.linalg.LinAlgError:
            inverse = None
        if inverse is not None:
            denominator = np.einsum("mk,mk->k", np.conj(weights), inverse @ weights).real
            if np.all(denominator > 0.0):
                power += 1.0 / denominator
                continue
        weighted = covariance_hermitian @ weights
        power += np.einsum("mk,mk->k", np.conj(weights), weighted).real / float(m * m)
    return power


def rectangular_grid(
    alt_lo: float = 15.0,
    alt_hi: float = 90.0,
    az_lo: float = -180.0,
    az_hi: float = 180.0,
    alt_step: float = 1.0,
    az_step: float = 2.0,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """Regular alt/az grid for a heat map (the repo samples the same estimator on a Fibonacci grid)."""
    alt_values = np.arange(alt_lo, alt_hi + 0.5 * alt_step, alt_step)
    az_values = np.arange(az_lo, az_hi, az_step)
    alt, az = np.meshgrid(alt_values, az_values, indexing="ij")
    return alt.ravel(), az.ravel(), alt, az
