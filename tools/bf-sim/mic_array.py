"""Microphone array geometry and steering vectors.

The coordinate system and angle convention are identical to the server:
    u(alt, az) = [cos(alt) sin(az), cos(alt) cos(az), sin(alt)]
    time delay of a wave arriving from u at element p:  tau = -(p . u) / c
    steering vector:  ps(f) = exp(-j 2 pi f tau)

The array is loaded from configs/array_config.json and sorted into ADC channel
order (A1..A8, B1..B8), exactly like BeamFormingArrayBase::LoadArrayFromJson().
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

import numpy as np


ADC_CHANNEL_ORDER: tuple[str, ...] = tuple(f"A{i}" for i in range(1, 9)) + tuple(
    f"B{i}" for i in range(1, 9)
)


@dataclass(frozen=True)
class MicrophoneArray:
    channels: tuple[str, ...]
    positions: np.ndarray  # (M, 3), metres, relative to the array reference point
    max_position_error: float
    wave_velocity: float

    @property
    def size(self) -> int:
        return self.positions.shape[0]

    def unit_vectors(self, alt_deg, az_deg) -> np.ndarray:
        """Pointing vector(s); scalars -> (3,), arrays -> (..., 3)."""
        alt = np.deg2rad(np.asarray(alt_deg, dtype=float))
        az = np.deg2rad(np.asarray(az_deg, dtype=float))
        alt, az = np.broadcast_arrays(alt, az)
        vec = np.stack(
            [np.cos(alt) * np.sin(az), np.cos(alt) * np.cos(az), np.sin(alt)],
            axis=-1,
        )
        return vec / np.linalg.norm(vec, axis=-1, keepdims=True)

    def delays(self, alt_deg, az_deg) -> np.ndarray:
        """Arrival delays relative to the reference point, shape (M, K)."""
        u = np.atleast_2d(self.unit_vectors(alt_deg, az_deg))  # (K, 3)
        return -(self.positions @ u.T) / self.wave_velocity

    def steering(self, alt_deg, az_deg, frequencies: np.ndarray) -> np.ndarray:
        """Steering matrix ps of shape (M, F) for one direction."""
        tau = self.delays(alt_deg, az_deg)  # (M, 1)
        return np.exp(-2j * np.pi * tau * np.asarray(frequencies)[None, :])

    def reference_index(self) -> int:
        """Element closest to the array phase centre (used as the no-BF reference)."""
        return int(np.argmin(np.linalg.norm(self.positions, axis=1)))


def load_array(path: str | Path, wave_velocity: float) -> MicrophoneArray:
    """Load the array geometry in ADC channel order (A1..A8, B1..B8)."""
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    node = data["beam_forming_array"]
    entries = node["array"]
    info = node["info"]

    by_channel = {entry["adc-channel"]: entry for entry in entries}
    if set(by_channel) != set(ADC_CHANNEL_ORDER):
        raise ValueError("array_config.json must contain every ADC channel exactly once")

    positions = np.array(
        [
            [
                float(by_channel[ch]["position-x"]),
                float(by_channel[ch]["position-y"]),
                float(by_channel[ch]["position-z"]),
            ]
            for ch in ADC_CHANNEL_ORDER
        ],
        dtype=float,
    )
    return MicrophoneArray(
        channels=ADC_CHANNEL_ORDER,
        positions=positions,
        max_position_error=float(info["max-element-position-error-radius"]),
        wave_velocity=wave_velocity,
    )
