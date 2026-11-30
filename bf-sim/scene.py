"""Virtual 3-D sound field: a point source, a directional interferer and sensor noise.

Propagation uses exact spherical delays ``r_m / c`` from the point source to every
microphone; the common ``R / c`` delay of the array reference point is removed so
the source waveform is referenced to the array centre.  Amplitudes decay as
``R / r_m``.  For the default 10 m distance the wavefront curvature across the
~0.2 m aperture is far below a millimetre, so the plane-wave steering model used
by the server is an excellent approximation.
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np
from scipy.signal import butter, sosfiltfilt

from config import BeamformingConfig, SceneConfig
from mic_array import MicrophoneArray


@dataclass(frozen=True)
class SoundField:
    fs: float
    time: np.ndarray
    source_signal: np.ndarray          # origin-time waveform of the desired source
    source_channels: np.ndarray        # (M, N) desired-source component at every mic
    noise_channels: np.ndarray         # (M, N) interferer + sensor-noise component
    source_delays: np.ndarray          # (M,) spherical delay relative to the reference
    interferer_delays: np.ndarray      # (M,)
    source_amplitudes: np.ndarray      # (M,) R / r_m
    interferer_amplitudes: np.ndarray  # (M,)
    reference_index: int

    @property
    def reference_signal(self) -> np.ndarray:
        """Single-microphone output (no beamforming)."""
        return self.source_channels[self.reference_index] + self.noise_channels[self.reference_index]


def _band_noise(n_samples: int, rng: np.random.Generator, sos: np.ndarray) -> np.ndarray:
    """Unit-RMS band-limited Gaussian noise."""
    noise = sosfiltfilt(sos, rng.standard_normal(n_samples))
    return noise / np.sqrt(np.mean(noise * noise))


def simulate_sound_field(
    microphone_array: MicrophoneArray,
    scene: SceneConfig,
    beamforming: BeamformingConfig,
) -> SoundField:
    fs = beamforming.fs
    total = beamforming.covariance_frames * beamforming.frame_length + int(
        round(beamforming.evaluation_seconds * fs)
    )
    margin = int(round(0.02 * fs))  # 20 ms of headroom for the largest propagation delay
    t_full = (np.arange(total + 2 * margin, dtype=float) - margin) / fs
    t_main = np.arange(total, dtype=float) / fs

    rng = np.random.default_rng(scene.seed)
    sos = butter(4, scene.noise_band, btype="bandpass", fs=fs, output="sos")

    # True microphone positions differ from the nominal geometry by up to the
    # configured position-error radius.  The beamformer keeps using the nominal
    # geometry; DCRCB's error radius exists precisely to absorb this mismatch.
    true_positions = microphone_array.positions.copy()
    if scene.position_error_radius_m > 0.0:
        error_rng = np.random.default_rng(scene.seed + 1)
        direction = error_rng.normal(size=true_positions.shape)
        direction /= np.linalg.norm(direction, axis=1, keepdims=True)
        radius = scene.position_error_radius_m * np.sqrt(
            error_rng.uniform(0.0, 1.0, (microphone_array.size, 1))
        )
        true_positions += direction * radius

    # Desired source: broadband noise plus a few tones.
    source_full = _band_noise(t_full.size, rng, sos) * scene.source_band_rms
    for frequency, amplitude in scene.source_tones:
        source_full += amplitude * np.sin(
            2.0 * np.pi * frequency * t_full + rng.uniform(0.0, 2.0 * np.pi)
        )
    source_position = scene.source_distance * microphone_array.unit_vectors(
        scene.source_alt, scene.source_az
    )
    source_channels, source_delays, source_amplitudes = _propagate(
        source_full,
        t_full,
        t_main,
        source_position,
        true_positions,
        microphone_array.wave_velocity,
    )

    # Directional interferer.
    interferer_full = _band_noise(t_full.size, rng, sos) * scene.interferer_rms
    interferer_position = scene.interferer_distance * microphone_array.unit_vectors(
        scene.interferer_alt, scene.interferer_az
    )
    interferer_channels, interferer_delays, interferer_amplitudes = _propagate(
        interferer_full,
        t_full,
        t_main,
        interferer_position,
        true_positions,
        microphone_array.wave_velocity,
    )

    # Independent sensor/ambient noise at every microphone.
    white = rng.standard_normal((microphone_array.size, total))
    sensor = sosfiltfilt(sos, white, axis=1)
    sensor *= scene.sensor_noise_rms / np.sqrt(np.mean(sensor * sensor, axis=1, keepdims=True))

    return SoundField(
        fs=fs,
        time=t_main,
        source_signal=source_full[margin : margin + total],
        source_channels=source_channels,
        noise_channels=interferer_channels + sensor,
        source_delays=source_delays,
        interferer_delays=interferer_delays,
        source_amplitudes=source_amplitudes,
        interferer_amplitudes=interferer_amplitudes,
        reference_index=microphone_array.reference_index(),
    )


def _propagate(
    signal: np.ndarray,
    t_full: np.ndarray,
    t_main: np.ndarray,
    source_position: np.ndarray,
    mic_positions: np.ndarray,
    wave_velocity: float,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Delay and attenuate a point-source waveform at every microphone."""
    distances = np.linalg.norm(source_position - mic_positions, axis=1)
    reference_distance = float(np.linalg.norm(source_position))
    delays = (distances - reference_distance) / wave_velocity
    amplitude = reference_distance / distances
    channels = np.empty((mic_positions.shape[0], t_main.size), dtype=float)
    for index in range(mic_positions.shape[0]):
        channels[index] = amplitude[index] * np.interp(
            t_main - delays[index], t_full, signal, left=0.0, right=0.0
        )
    return channels, delays, amplitude
