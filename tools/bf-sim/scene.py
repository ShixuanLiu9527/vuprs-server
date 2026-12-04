"""Virtual 3-D sound field: a point source, several interferers, a diffuse field and sensor noise.

Propagation uses exact spherical delays ``r_m / c`` from the point source to every
microphone; the common ``R / c`` delay of the array reference point is removed so
the source waveform is referenced to the array centre.  Amplitudes decay as
``R / r_m``.  For the default 10 m distance the wavefront curvature across the
~0.2 m aperture is far below a millimetre, so the plane-wave steering model used
by the server is an excellent approximation.
"""

from __future__ import annotations

from dataclasses import dataclass, replace

import numpy as np
from scipy.signal import butter, sosfiltfilt

from config import BeamformingConfig, SceneConfig
from mic_array import MicrophoneArray


def _angular_separation(alt1: float, az1: float, alt2: float, az2: float) -> float:
    """Great-circle angle between two altitude/azimuth directions, in degrees."""
    a1, z1, a2, z2 = np.radians([alt1, az1, alt2, az2])
    cosine = np.sin(a1) * np.sin(a2) + np.cos(a1) * np.cos(a2) * np.cos(z1 - z2)
    return float(np.degrees(np.arccos(np.clip(cosine, -1.0, 1.0))))


def sample_scene_directions(
    scene: SceneConfig,
    rng: np.random.Generator,
    source_alt: float | None = None,
    source_az: float | None = None,
    interferer_alt: float | None = None,
    interferer_az: float | None = None,
) -> SceneConfig:
    """Fill missing source/interferer directions with random, separated values.

    A random pair is kept at least 40 deg apart so the interferer stays outside
    the source main lobe.  Passing both coordinates of a direction fixes it.
    """
    random_source = source_alt is None and source_az is None
    random_interferer = interferer_alt is None and interferer_az is None
    if not random_source:
        source_alt = scene.source_alt if source_alt is None else source_alt
        source_az = scene.source_az if source_az is None else source_az
    if not random_interferer:
        interferer_alt = scene.interferer_alt if interferer_alt is None else interferer_alt
        interferer_az = scene.interferer_az if interferer_az is None else interferer_az

    if random_source:
        for _ in range(1000):
            source_alt = float(rng.uniform(20.0, 75.0))
            source_az = float(rng.uniform(-180.0, 180.0))
            if random_interferer or _angular_separation(
                source_alt, source_az, interferer_alt, interferer_az
            ) >= 40.0:
                break
        else:
            raise RuntimeError("Could not sample a separated source direction")
    if random_interferer:
        for _ in range(1000):
            interferer_alt = float(rng.uniform(15.0, 80.0))
            interferer_az = float(rng.uniform(-180.0, 180.0))
            if _angular_separation(source_alt, source_az, interferer_alt, interferer_az) >= 40.0:
                break
        else:
            raise RuntimeError("Could not sample a separated interferer direction")

    return replace(
        scene,
        source_alt=source_alt,
        source_az=source_az,
        interferer_alt=interferer_alt,
        interferer_az=interferer_az,
    )


@dataclass(frozen=True)
class SoundField:
    fs: float
    time: np.ndarray
    source_signal: np.ndarray          # origin-time waveform of the desired source
    source_channels: np.ndarray        # (M, N) desired-source component at every mic
    noise_channels: np.ndarray         # (M, N) interferer + sensor-noise component
    source_delays: np.ndarray          # (M,) spherical delay relative to the reference
    source_amplitudes: np.ndarray      # (M,) R / r_m
    noise_source_delays: np.ndarray    # (K, M) spherical delays of the directional noise sources
    noise_source_amplitudes: np.ndarray  # (K, M) R / r_m
    noise_source_alts: np.ndarray      # (K,) directions for plotting
    noise_source_azs: np.ndarray
    interferer_delays: np.ndarray      # (M,) first directional noise source (compatibility)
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

    # Directional noise sources: the configured first source plus random extras.
    noise_directions = [(scene.interferer_alt, scene.interferer_az)]
    for _ in range(scene.interferer_count - 1):
        for _ in range(1000):
            alt = float(rng.uniform(15.0, 80.0))
            az = float(rng.uniform(-180.0, 180.0))
            if all(
                _angular_separation(alt, az, other_alt, other_az) >= 30.0
                for other_alt, other_az in [(scene.source_alt, scene.source_az), *noise_directions]
            ):
                noise_directions.append((alt, az))
                break
        else:
            raise RuntimeError("Could not sample separated noise-source directions")

    interferer_channels = np.zeros((microphone_array.size, total), dtype=float)
    noise_source_delays = []
    noise_source_amplitudes = []
    for alt, az in noise_directions:
        noise_full = _band_noise(t_full.size, rng, sos) * scene.interferer_rms
        noise_position = scene.interferer_distance * microphone_array.unit_vectors(alt, az)
        channels, delays, amplitudes = _propagate(
            noise_full,
            t_full,
            t_main,
            noise_position,
            true_positions,
            microphone_array.wave_velocity,
        )
        interferer_channels += channels
        noise_source_delays.append(delays)
        noise_source_amplitudes.append(amplitudes)

    # Diffuse (spatially random) field: independent random-direction plane waves.
    diffuse_channels = np.zeros_like(interferer_channels)
    wave_rms = scene.diffuse_noise_rms / np.sqrt(scene.diffuse_wave_count)
    if scene.diffuse_noise_rms > 0.0:
        for _ in range(scene.diffuse_wave_count):
            alt = float(rng.uniform(-80.0, 80.0))
            az = float(rng.uniform(-180.0, 180.0))
            diffuse_full = _band_noise(t_full.size, rng, sos) * wave_rms
            diffuse_position = scene.interferer_distance * microphone_array.unit_vectors(alt, az)
            channels, _, _ = _propagate(
                diffuse_full,
                t_full,
                t_main,
                diffuse_position,
                true_positions,
                microphone_array.wave_velocity,
            )
            diffuse_channels += channels

    # Independent sensor/ambient noise at every microphone.
    white = rng.standard_normal((microphone_array.size, total))
    sensor = sosfiltfilt(sos, white, axis=1)
    sensor *= scene.sensor_noise_rms / np.sqrt(np.mean(sensor * sensor, axis=1, keepdims=True))

    noise_source_delays = np.asarray(noise_source_delays)
    noise_source_amplitudes = np.asarray(noise_source_amplitudes)
    return SoundField(
        fs=fs,
        time=t_main,
        source_signal=source_full[margin : margin + total],
        source_channels=source_channels,
        noise_channels=interferer_channels + diffuse_channels + sensor,
        source_delays=source_delays,
        source_amplitudes=source_amplitudes,
        noise_source_delays=noise_source_delays,
        noise_source_amplitudes=noise_source_amplitudes,
        noise_source_alts=np.asarray([alt for alt, _ in noise_directions]),
        noise_source_azs=np.asarray([az for _, az in noise_directions]),
        interferer_delays=noise_source_delays[0],
        interferer_amplitudes=noise_source_amplitudes[0],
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
