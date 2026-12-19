# BeamEdge Network Communication Protocol

[← Back to home](../README.md)

<b>English</b> &nbsp;|&nbsp; <a href="./protocol_cmd_cn.md">简体中文</a>

> Protocol version: 1
> Transport: TCP, control port 8080 + update port 8081, little-endian
> Implementation: `server/net/` (Asio 1.30.2, Standalone)
> Related: [Update Flow](update_flow.md)

## 1. Transport Model

- TCP stream protocol. The default control port is `8080`; the default server update port is `8081`.
- Every frame consists of a fixed 40-byte header followed by exactly `payload_bytes` bytes of payload.
- Control port (`8080`): the client sends `CONTROL_REQUEST` frames and optional `MODEL_DATA` frames; the server sends `CONTROL_RESPONSE` frames and pushes `BF_DATA`, `SCAN_DATA` and `INFERENCE_DATA` frames.
- Only one control client is maintained at a time; a new connection replaces the old one.
- Control responses have transmission priority over queued data frames. A single writer serializes all output, so frames never interleave.
- Update port (`8081`): the client uploads a release package to the server using `UPDATE_*` frames. It is separate from the control connection and uses the same 40-byte frame header.
- All multi-byte integer fields are little-endian. The JSON payload is UTF-8.

## 2. Frame Format

Every frame starts with this 40-byte header:

| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `magic` | bytes `"BEAM"` |
| 4 | 2 | `version` | protocol version, `1` |
| 6 | 2 | `type` | message type (section 3) |
| 8 | 4 | `flags` | reserved; senders set `0` |
| 12 | 4 | `payload_bytes` | payload length in bytes |
| 16 | 4 | `request_id` | pairs control requests and responses; `0` for data frames |
| 20 | 4 | `reserved` | reserved; senders set `0` |
| 24 | 8 | `sequence` | per-type frame sequence number; `0` for control frames; file byte offset for `UPDATE_CHUNK` |
| 32 | 8 | `timestamp_ns` | server send time in UTC Unix nanoseconds; `0` for client requests |

Decoding rules:

- Both sides read the complete 40-byte header first, then read exactly `payload_bytes` bytes. There is no tail marker or delimiter.
- `magic` must be `"BEAM"` and `version` must be `1`; otherwise the frame is invalid.
- `type` must be one of the values in section 3; unknown types are invalid.
- The protocol-level maximum payload is 8 MiB (`8388608` bytes). The control port additionally enforces `max-payload-bytes` from `configs/server_config.json` (default `8388608`).
- `request_id` in a `CONTROL_RESPONSE` equals the `request_id` of the corresponding `CONTROL_REQUEST`. Servers set `request_id` to `0` for pushed data frames.
- `sequence` starts at `1` for `BF_DATA`, `SCAN_DATA` and `INFERENCE_DATA` and increments independently for each stream. Clients detect dropped frames from gaps.

## 3. Message Types

| Value | Type | Port | Direction | Payload | Reference |
| ---: | :--- | :--- | :--- | :--- | :--- |
| `0x0001` | `CONTROL_REQUEST` | `8080` | client → server | JSON control request | section 4 |
| `0x0002` | `CONTROL_RESPONSE` | `8080` | server → client | JSON control response | section 4 |
| `0x0003` | `BF_DATA` | `8080` | server → client | 32-byte data header + samples | section 5 |
| `0x0004` | `SCAN_DATA` | `8080` | server → client | 32-byte data header + scan values | section 6 |
| `0x0005` | `INFERENCE_DATA` | `8080` | server → client | 32-byte data header + Q31 tensor | section 7 |
| `0x0006` | `MODEL_DATA` | `8080` | client → server | raw model file chunk | section 12 |
| `0x0010` | `UPDATE_HELLO` | `8081` | client → server | JSON upload request | section 11 |
| `0x0011` | `UPDATE_READY` | `8081` | server → client | JSON upload response | section 11 |
| `0x0012` | `UPDATE_CHUNK` | `8081` | client → server | binary package chunk; `sequence` = file offset | section 11 |
| `0x0013` | `UPDATE_ACK` | `8081` | server → client | JSON chunk acknowledgement | section 11 |
| `0x0014` | `UPDATE_FINISH` | `8081` | client → server | JSON `{}` | section 11 |
| `0x0015` | `UPDATE_RESULT` | `8081` | server → client | JSON upload result | section 11 |

Direction and port rules:

- The control port accepts only `CONTROL_REQUEST` and `MODEL_DATA` from the client.
- The update port accepts `UPDATE_HELLO` first, followed by `UPDATE_CHUNK` and `UPDATE_FINISH`.
- `MODEL_DATA` is accepted only on the control port; `UPDATE_*` messages are used only on the update port.

## 4. Control Protocol

### 4.1 Request and Response Envelope

Request (`CONTROL_REQUEST`):

```json
{"cmd":"start","params":{}}
```

| Field | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `cmd` | string | yes | command name |
| `params` | object | no | command parameters; defaults to `{}` when omitted |

Response (`CONTROL_RESPONSE`):

```json
{"ok":true,"cmd":"start","error":0,"info":"","params":{}}
```

| Field | Type | Description |
| :--- | :--- | :--- |
| `ok` | boolean | `true` when `error` is `0`; `false` otherwise |
| `cmd` | string | command name from the request; `"invalid"` when the request envelope is malformed |
| `error` | integer | control error code (section 4.3) |
| `info` | string | human-readable result or error detail; empty on success unless noted |
| `params` | object | command-specific result object; empty `{}` when the command returns no fields |

Envelope rules:

- The request payload must be a JSON object with a string `cmd`. Invalid JSON, a non-object payload, or a missing/non-string `cmd` returns error `1` with `"cmd":"invalid"`.
- If `params` is present and is not a JSON object, the server returns error `3` with the original `cmd`.
- The server copies the frame header `request_id` into the response header and sets `sequence` to `0`.
- Command execution is serialized on a dedicated control worker thread. `ping` is the exception: it is answered directly on the network thread.
- Control responses are sent through a priority queue ahead of pending data frames.

### 4.2 JSON Value Conventions

- Numeric parameters and numeric result fields are encoded as decimal JSON strings, for example `{"fs":"50000.0"}` and `{"length":"256"}`.
- Boolean-like flags use the strings `"0"` and `"1"`, for example `running`, `scan_enabled`, `inference_ready`.
- `array_config` and `fir_config` are nested JSON objects; their leaf numeric values follow the corresponding config file format.
- For `size` (`model_update_begin`, `UPDATE_HELLO`) and `length` (`set_fir_config`), the server also accepts an unsigned JSON integer. Strings are the canonical form for all numeric fields.
- The `channel` parameter of `change_beamformer` accepts an ADC channel name (`A1`-`A8`, `B1`-`B8`) or a 0-based index (`0`-`15`, as a string or JSON integer).
- Fields not mentioned in a command's parameter table are ignored. Optional fields omitted from a request keep their current configured value.

### 4.3 Error Codes

| Code | Name | Meaning |
| ---: | :--- | :--- |
| `0` | `OK` | success |
| `1` | `INVALID_JSON` | malformed JSON request, missing/invalid `cmd`, or unreadable request payload |
| `2` | `UNKNOWN_COMMAND` | `cmd` is not a supported command |
| `3` | `INVALID_PARAMS` | missing/invalid parameter or failed configuration validation |
| `4` | `NOT_READY` | device/algorithm/config/model path/update manager not ready, or start/change/apply failed |
| `5` | `BUSY` | control worker queue full, model upload already active, or conflicting operation |
| `6` | `INTERNAL` | internal error such as hardware stop/redirect failure, file I/O error, or invalid config file |
| `7` | `UNAUTHORIZED` | missing or invalid update token |
| `8` | `UPDATING` | a server update is active, or `update_cancel` was called while applying |

### 4.4 Authentication and Update-State Rules

Update token:

- `configs/server_config.json` contains `update-token` and `update-port`.
- Commands requiring `params.token`: `update_prepare`, `update_cancel`, `model_update_begin`, `model_update_end`, `model_update_abort`.
- A missing or mismatched token returns error `7`.
- An empty `update-token` disables the update listener on port `8081` and causes all token checks to fail.

Active server update:

- The update state is one of `idle`, `prepared`, `receiving`, `verifying`, `applying`, `success`, `failed`, `rolled_back`.
- While the state is `prepared`, `receiving`, `verifying` or `applying`, the control port accepts only `ack`, `get_status`, `update_status`, `update_cancel` and `get_array_config`. All other commands return error `8`.
- `ping` is handled on the network thread before command dispatch and continues to work while an update is active.
- While a model upload is active, `update_prepare` returns error `5`; while a server update is active, model update commands return error `8`.
- `update_cancel` is allowed during active update states except `applying`, where it returns error `8`.

### 4.5 Command Summary

| Command | params | Description |
| :--- | :--- | :--- |
| `ack` | `{}` | protocol/server version, capabilities, inference metadata, limits |
| `ping` | `{}` | heartbeat; returns `server_time_ns` |
| `start` | `{}` | start the beamformer with the current configuration |
| `stop` | `{}` | stop the beamformer and reset hardware |
| `reset` | `{}` | stop and restart with the current configuration |
| `change_beamformer` | `{"beamformer":"mvdr"}` | switch algorithm: `mvdr`, `cbf`, `dcrcb`, `no_bf`; `no_bf` accepts optional `channel` to select the pass-through channel |
| `change_scan_taper` | `{"taper":"chebyshev","sidelobe_level_db":"30"}` | select CBF scan amplitude taper: `none`, `chebyshev` |
| `redirect` | `{"alt":"44.32","az":"-121.34"}` | change pointing direction |
| `validate_config` | partial algorithm parameters | validate candidate algorithm parameters without applying |
| `change_algorithm_parameters` | partial algorithm parameters | validate, apply and restart with new parameters |
| `read_algorithm_parameters` | `{}` | read current algorithm parameters |
| `enable_scan` | `{"points":"70","alt_min":"15.0","algorithm":"mvdr_dl"}` | configure and enable scan frame push |
| `disable_scan` | `{}` | disable scan frame push |
| `get_status` | `{}` | running/scan/inference/update status |
| `get_array_config` | `{}` | return the saved `array_config.json` as `params.array_config` |
| `set_array_config` | `{"array_config":{...}}` | validate and persist `configs/array_config.json` |
| `set_fir_config` | `{"length":"128"}` | validate and persist the FIR length in `configs/fir_config.json` |
| `update_prepare` | `{"token":"..."}` | stop signal processing and prepare a server update |
| `update_cancel` | `{"token":"..."}` | cancel a pending server update |
| `update_status` | `{}` | return server update state and metadata |
| `model_update_begin` | `{"token":"...","size":"...","sha256":"..."}` | start a model file upload |
| `model_update_end` | `{"token":"..."}` | verify and replace the model file |
| `model_update_abort` | `{"token":"..."}` | cancel the model upload and remove the temporary file |

### 4.6 Command Reference

Every command response uses the envelope from section 4.1. The tables below list the command-specific `params` for requests and responses. All numeric fields are decimal strings unless stated otherwise.

#### 4.6.1 Session and Capability Commands

##### `ping`

| Item | Description |
| :--- | :--- |
| Request `params` | none (`{}`) |
| Response `params` | `server_time_ns` (string): server UTC Unix time in nanoseconds |
| Errors | none |

Example response:

```json
{"ok":true,"cmd":"ping","error":0,"info":"","params":{"server_time_ns":"1765180800123456789"}}
```

`ping` is answered immediately on the network thread and is not queued behind `start`/`stop` or other control commands. Clients should send it periodically (for example every 2 seconds) and reconnect after several missed or late replies. The server does not initiate pings.

##### `ack`

Request `params`: none (`{}`).

Response `params`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `protocol_version` | string | `"1"` |
| `server_version` | string | `version` from `./version.json`; `"unknown"` if missing or invalid |
| `capabilities` | object | `{"bf":"1","scan":"1","inference":"0" / "1"}` |
| `inference_tensor_length` | string | output tensor element count; `"0"` when inference is unavailable |
| `inference_format` | string | `"q31"` |
| `limits` | object | server limits table below |

`limits` fields:

| Field | Description |
| :--- | :--- |
| `min_fs` | minimum supported sampling frequency in Hz (`10.0`) |
| `max_fs` | maximum sampling frequency supported by the ADC controller |
| `min_frequency` | minimum beamforming band edge in Hz (`10.0`) |
| `max_frequency` | maximum beamforming band edge in Hz (`max_fs / 2`) |
| `fft_points` | circular buffer / FFT point count (`1024` in the default config) |
| `dma_buffer_points` | DMA buffer size in samples derived from `fs` (targets `DMA_TARGET_BLOCKS_PER_SECOND` completed blocks per second, configurable in `core/config.h`) |
| `dma_buffer_count` | DMA descriptor ring count derived from `fs` (targets `DMA_RING_CYCLE_TARGET_MS` ring cycle time, capped by hardware DDR and SG BRAM capacity, configurable in `core/config.h`) |
| `fir_length` | current configured FIR filter length |
| `fir_min_length` | minimum supported FIR filter length from `fir_config.json` |
| `fir_max_length` | maximum FIR filter length reported by the FPGA |
| `inference_frame_time_ms` | inference frame time in milliseconds |
| `inference_enabled` | `"0"` or `"1"` |
| `max_scan_points` | maximum `points` accepted by `enable_scan` (`10000`) |
| `min_scan_alt_deg` | minimum scan altitude in degrees (`1.0`) |
| `max_wave_velocity` | maximum wave velocity in m/s (`100000.0`) |

Errors: none normally.

##### `get_status`

Request `params`: none (`{}`).

Response `params`:

| Field | Description |
| :--- | :--- |
| `running` | `"1"` while the beamformer is running, otherwise `"0"` |
| `beamformer` | current algorithm name: `mvdr`, `cbf`, `dcrcb` or `no_bf` |
| `no_bf_channel` | selected `no_bf` ADC channel name (`A1`-`A8`, `B1`-`B8`); initially `A1` |
| `no_bf_channel_index` | selected `no_bf` channel index (`0`-`15`); initially `0` |
| `fs` | configured sampling frequency |
| `scan_points` | configured scan grid `points` |
| `scan_alt_min` | configured scan minimum altitude in degrees |
| `scan_algorithm` | `"mvdr_dl"` or `"cbf"` |
| `scan_taper` | CBF scan amplitude taper type: `"none"` or `"chebyshev"` |
| `scan_taper_sidelobe_level_db` | Chebyshev scan taper target sidelobe attenuation in dB |
| `scan_enabled` | `"1"` when scan push is enabled, otherwise `"0"` |
| `inference_ready` | `"1"` when inference is available, otherwise `"0"` |
| `inference_tensor_length` | output tensor element count; `"0"` when unavailable |
| `inference_format` | `"q31"` |
| `data_client` | `"1"` while a data client session is attached, otherwise `"0"` |
| `protocol_version` | `"1"` |
| `server_version` | `version` from `./version.json` |
| `update_state` | current update state (section 11.5) |

Errors: none normally.

#### 4.6.2 Beamformer Control Commands

Algorithm parameter fields used by `validate_config` and `change_algorithm_parameters`:

| Field | Constraints | Description |
| :--- | :--- | :--- |
| `fs` | finite, `10 <= fs <= max_fs` and supported by the ADC | sampling frequency in Hz |
| `wave_velocity` | finite, `0 < wave_velocity <= 100000` | wave velocity in m/s |
| `lower_frequency` | finite, `10 <= lower_frequency < fs/2` | lower band edge in Hz |
| `upper_frequency` | finite, `10 <= upper_frequency < fs/2`, `lower_frequency < upper_frequency` | upper band edge in Hz |
| `snapshot_window_size` | finite, `>= 1.0` | covariance snapshots window size |
| `covariance_average_index` | finite, `0 <= index < 1` | covariance frequency averaging index |

Validation also checks the configured DMA buffer count/points and queue depth against hardware limits.

##### `start`

Request `params`: none (`{}`).
Response `params`: none.

Validates the current configuration and starts (or restarts) the beamformer. Errors: `3` current configuration is invalid; `4` start failed.

##### `stop`

Request `params`: none (`{}`).
Response `params`: none.

Stops signal processing threads and resets hardware. Errors: `6` stop failed.

##### `reset`

Request `params`: none (`{}`).
Response `params`: none.

Stops and restarts the beamformer using the current configuration. Errors: `4` stop or restart failed.

##### `change_beamformer`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `beamformer` | string | yes | `mvdr`, `cbf`, `dcrcb` or `no_bf`; `no_bf` bypasses weight solving and outputs the selected raw ADC channel through the FIR bank |
| `channel` | string or integer | no | only valid for `no_bf`: ADC channel id (`0`-`15`, `A1`=0, ..., `B8`=15) or channel name `A1`-`A8`/`B1`-`B8`; omitted defaults to `A1` (channel 0). Other algorithms with this field return error `3` |

Response `params`: for `no_bf`, returns `channel` (channel name) and `channel_index` (`"0"`-`"15"`); empty object `{}` for other algorithms.

Stops the beamformer, binds the selected algorithm, updates the reported `beamformer` name and selected `no_bf` channel, then restarts with the current configuration. The covariance matrix is retained across algorithm changes. Errors: `3` missing or invalid algorithm, invalid `channel`, or `channel` used with a non-`no_bf` algorithm; `4` stop/change/start failed.

##### `redirect`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `alt` | string | yes | target altitude in degrees, `[-90, 90]` |
| `az` | string | yes | target azimuth in degrees, `[-180, 180]` |

Response `params`: none.

Updates the pointing direction and hardware predelay using the current `wave_velocity`. Errors: `3` invalid `alt`/`az`; `6` redirect failed.

##### `validate_config`

Request `params`: optional subset of the algorithm parameter fields above; omitted fields use current values.

Response `params`:

| Field | Description |
| :--- | :--- |
| `frequency_resolution_hz` | FFT bin spacing `fs / fft_points` |
| `band_bins` | number of FFT bins covered by `[lower_frequency, upper_frequency]` |
| `inference_frame_samples` | samples required for one inference frame at `fs`; `"0"` when inference is unavailable |
| `dma_buffer_points` | candidate DMA buffer size derived from the candidate `fs` |
| `fir_length` | current FIR filter length |
| `snapshot_time_seconds` | `snapshot_window_size * fft_points / fs` |
| `block_period_seconds` | `dma_buffer_points / fs` |
| `warnings` | semicolon-separated warnings: band covers fewer than 16 bins, or DMA buffer is shorter than one inference frame |

Does not change configuration or restart the beamformer. Errors: `3` invalid parameters or configuration.

##### `change_algorithm_parameters`

Request `params`: optional subset of the algorithm parameter fields above; omitted fields keep current values.

Response `params`: none.

Validates the candidate configuration, stops the beamformer, applies it and restarts. The stored configuration is updated only when the operation succeeds. Errors: `3` invalid parameters or configuration; `4` applying/restart failed.

##### `read_algorithm_parameters`

Request `params`: none (`{}`).

Response `params`:

| Field | Description |
| :--- | :--- |
| `fs` | sampling frequency Hz |
| `wave_velocity` | wave velocity m/s |
| `lower_frequency` | lower band edge Hz |
| `upper_frequency` | upper band edge Hz |
| `snapshot_window_size` | covariance snapshots window size |
| `covariance_average_index` | covariance frequency averaging index |

Errors: none normally.

#### 4.6.3 Scan Control Commands

##### `change_scan_taper`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `taper` | string | yes | spatial amplitude taper for CBF scan mode: `none` (uniform) or `chebyshev` |
| `sidelobe_level_db` | string | no | Chebyshev target sidelobe attenuation in dB, in `[10, 80]`; omitted keeps the current value |

Response `params`:

| Field | Description |
| :--- | :--- |
| `taper` | current taper type |
| `sidelobe_level_db` | current Chebyshev sidelobe attenuation in dB |

Sets the CBF scan amplitude taper. `chebyshev` uses a Dolph-Chebyshev window mapped by normalized element distance from the array center and normalized to sum to 1. The beamformer is not restarted; when scan is enabled, the new taper is used on the next scan update. MVDR-DL scan mode remains adaptive and does not use the fixed amplitude taper. Default: `chebyshev`, `30` dB. Errors: `3` invalid taper or sidelobe level; `6` scan options failed.

##### `enable_scan`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `points` | string | yes | scan grid half-count, integer in `[1, 10000]` |
| `alt_min` | string | yes | minimum altitude in degrees, in `[1.0, 90.0]` |
| `algorithm` | string | no | `"mvdr_dl"` (default) or `"cbf"` |

Response `params`: none.

Updates scan grid and algorithm options using the current `wave_velocity` and enables `SCAN_DATA` push. MVDR-DL falls back to uniform CBF per frequency bin when the loaded solve fails. CBF scan mode uses the taper selected by `change_scan_taper`. Scan frames are rate-limited to at most `SCAN_MAX_RATE_HZ` (60 Hz). Errors: `3` invalid parameters; `6` scan options failed.

##### `disable_scan`

Request `params`: none (`{}`).
Response `params`: none.

Disables `SCAN_DATA` push. Errors: none normally.

#### 4.6.4 Persistent Configuration Commands

##### `get_array_config`

Request `params`: none (`{}`).

Response `params`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `array_config` | object | parsed contents of `configs/array_config.json` |

Allowed while a server update is active. Errors: `4` config path missing or file cannot be opened; `6` invalid JSON in the config file.

##### `set_array_config`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `array_config` | object | yes | full array configuration object using the `configs/array_config.json` schema |

Response `params`:

| Field | Value | Description |
| :--- | :--- | :--- |
| `effective` | `"next_start"` | new geometry takes effect on the next server start |

The server writes a temporary file, validates the geometry with the same `BeamFormingArray` rules used at startup, then atomically renames it to `configs/array_config.json`. The running beamformer is not restarted. Errors: `3` missing/invalid array object or geometry; `4` config path missing; `6` file write/replace failure; `8` server update active.

##### `set_fir_config`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `length` | string or integer | yes* | new FIR filter length; must be a power of two |
| `fir_config` | object | no | alternative wrapper containing `length`; when present, `fir_config.length` is used |

\* `length` is required either at the top level or inside `fir_config`.

Response `params`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `length` | string | accepted FIR filter length |
| `effective` | string | `"next_start"` |

The length must be a power of two within `[fir_min_length, fir_max_length]` reported by `ack.params.limits`. With the default hardware and config, valid values are `16, 32, 64, 128, 256, 512`. The server updates only `length`, preserves the other fields and atomically writes `configs/fir_config.json` without restarting the beamformer. The same power-of-two rule is enforced when the server loads `fir_config.json` at startup. Errors: `3` invalid/missing length or not a power of two/out of range; `4` config path missing or unreadable; `6` invalid config JSON or file write/replace failure; `8` server update active.

#### 4.6.5 Update and Model Update Commands

##### `update_prepare`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `token` | string | yes | update token from `configs/server_config.json` |
| `force` | string or boolean | no | `"1"`/`true` skips the hardware-config equality check and replaces `configs/hardware/fpga_config.json` during apply; default false |

Response `params`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `update_port` | string | update listener port (`update-port`) |
| `current_version` | string | installed server version |
| `max_chunk_bytes` | string | suggested chunk size (`"1048576"`, 1 MiB) |

Stops the beamformer and all signal processing, resets hardware, clears previous staging files and sets the update state to `prepared`. The update port must then be used for upload. With `force` enabled, package verification skips only the installed-vs-package `configs/hardware/fpga_config.json` equality check; SHA-256, archive safety, version metadata, architecture and kernel vermagic checks still apply, and the package hardware config is installed during apply. Errors: `3` invalid force value; `4` update manager unavailable; `5` model upload in progress; `6` beamformer stop or state write failed; `7` invalid token; `8` another server update is active.

##### `update_cancel`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `token` | string | yes | update token |

Response `params`:

| Field | Value |
| :--- | :--- |
| `state` | `"idle"` |

Cancels a pending update, closes any upload file and removes staged package files. If the beamformer was running when `update_prepare` was called, a successful cancel restarts it with the current configuration. Not allowed while state is `applying` (error `8`). Errors: `4` update manager unavailable; `7` invalid token; `8` update is applying or cancel failed; `3`/`4`/`6` if cancelling succeeded but the beamformer restart failed.

##### `update_status`

Request `params`: none (`{}`).

Response `params`:

| Field | Description |
| :--- | :--- |
| `state` | `idle`, `prepared`, `receiving`, `verifying`, `applying`, `success`, `failed` or `rolled_back` |
| `from_version` | source version recorded in the update state |
| `to_version` | target version recorded for the update; may be empty before detection |
| `message` | last status or error message |
| `updated_at` | UTC timestamp of the last state change (`YYYY-MM-DDTHH:MM:SSZ`) |
| `current_version` | currently running server version |

Allowed while a server update is active. State is persisted in `beamedge/update_state.json`. Errors: none normally.

##### `model_update_begin`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `token` | string | yes | update token |
| `size` | string or integer | yes | model file size in bytes, `1` to `268435456` (256 MiB) |
| `sha256` | string | yes | 64 hexadecimal characters (case-insensitive) |

Response `params`:

| Field | Value |
| :--- | :--- |
| `restart_required` | `"1"` |

Opens `<model_path>.tmp` next to the path configured by `rknn-model.path` in `configs/rknn_config.json`. After this command, send raw model chunks as `MODEL_DATA` frames on the same connection. Errors: `3` invalid size or SHA-256; `4` model path not configured; `5` model upload already active; `6` cannot open temp file; `7` invalid token; `8` server update active.

##### `model_update_end`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `token` | string | yes | update token |

Response `params`:

| Field | Type | Description |
| :--- | :--- | :--- |
| `model_path` | string | configured target model path |
| `restart_required` | string | `"1"` |

Verifies that the received byte count equals `size` and the SHA-256 matches; on success atomically renames the temp file to the model path. On any failure the temp file is removed. The new model takes effect after the server restarts. Errors: `3` size or SHA-256 mismatch; `4` no active model upload; `6` rename failed; `7` invalid token; `8` server update active.

##### `model_update_abort`

| Parameter | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `token` | string | yes | update token |

Response `params`: none.

Closes the upload file, clears upload state and removes the temporary file. It is idempotent when no upload is active. Errors: `7` invalid token; `8` server update active.

## 5. BF_DATA

Payload layout: 32-byte data header followed by `sample_count` little-endian signed 32-bit Q16.16 samples.

| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `sample_rate_millihz` | sampling frequency in Hz × 1000 |
| 4 | 4 | `sample_count` | number of samples |
| 8 | 4 | `sample_format` | `1 = int32 Q16.16` |
| 12 | 20 | `reserved` | reserved, zero |
| 32 | `sample_count * 4` | `samples` | little-endian signed int32 Q16.16 samples |

- `payload_bytes` must equal `32 + sample_count * 4`.
- Sample conversion: `value = int32(raw) / 65536.0`.
- Frame header `sequence` increments for each BF frame; clients detect dropped frames from gaps.
- Frame header `request_id` is `0`; `timestamp_ns` is the server timestamp when the frame was created.
- Inference results are not carried in the BF data header; they are sent separately as `INFERENCE_DATA`.
- Frames are pushed while the beamformer is running and a control client session is attached.

## 6. SCAN_DATA

Payload layout: 32-byte data header followed by `data_points` little-endian unsigned 16-bit normalized values.

| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `points_half` | scan grid half-count from `enable_scan` `points` |
| 4 | 4 | `data_points` | number of values in this frame |
| 8 | 4 | `sample_rate_millihz` | sampling frequency in Hz × 1000 |
| 12 | 4 | `alt_min_mdeg` | signed int32, minimum altitude in degrees × 1000 |
| 16 | 4 | `min_power_mdb` | signed int32, minimum power in dB × 1000 |
| 20 | 4 | `max_power_mdb` | signed int32, maximum power in dB × 1000 |
| 24 | 4 | `scan_format` | `1 = uint16 min-max normalized` |
| 28 | 4 | `reserved` | reserved, zero |
| 32 | `data_points * 2` | `values` | little-endian uint16 values in `[0, 65535]` |

- `payload_bytes` must equal `32 + data_points * 2`.
- Regenerate the same Fibonacci scan grid from `points_half` and `alt_min_mdeg`, then match the actual count with `data_points`.
- Restore dB values from the normalized samples:

```text
power_dB = min_power_mdb / 1000
         + (raw / 65535.0) * (max_power_mdb - min_power_mdb) / 1000
```

- Frame header `sequence` increments for each scan frame.
- Frames are pushed while scan is enabled by `enable_scan` and a control client session is attached; `disable_scan` stops the push. The push rate is limited to at most `SCAN_MAX_RATE_HZ` (60 Hz).

## 7. INFERENCE_DATA

Payload layout: 32-byte data header followed by `tensor_length` little-endian signed 32-bit Q31 elements.

| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `tensor_length` | number of tensor elements |
| 4 | 4 | `data_format` | `1 = int32 Q31` |
| 8 | 24 | `reserved` | reserved, zero |
| 32 | `tensor_length * 4` | `tensor` | little-endian int32 Q31 elements |

- `payload_bytes` must equal `32 + tensor_length * 4`.
- Decode each element as `value = int32(raw) / 2^31`.
- Before conversion the server normalizes the output tensor by `max(abs(tensor))`; the magnitude before normalization is determined by the model output.
- `tensor_length` in every inference frame equals the `inference_tensor_length` reported by `ack` and `get_status`.
- Frame header `sequence` increments for each inference frame.
- Frames are pushed when inference is available, the beamformer is running and a control client session is attached. The push rate is limited to at most `INFERENCE_MAX_RATE_HZ` (10 Hz).

## 8. Sending and Backpressure

- Single control connection with a single writer; control responses take priority over queued data frames, and complete frames are written one at a time.
- A new control client connection replaces the previous session; the old session is closed.
- Data queue: `data-queue-frames` (default `64` frames). When full, the oldest frame is dropped; clients detect gaps through `sequence`.
- Control response queue: `control-queue-frames` (default `16` frames). When full, the connection is closed.
- Control worker queue: 64 commands by default. When full, the request is rejected immediately with error `5` (`control queue full`).
- Control commands execute serially in submission order on the control worker thread. `ping` is answered directly on the network thread.
- Inbound control-port payloads are limited by `max-payload-bytes` (default `8388608`). A payload exceeding the limit closes the connection.
- Outbound data frames are produced only while a client session exists; the beamformer also drops result callbacks when no session is attached.
- `get_status` reports the running state, current algorithm, scan options, inference availability, session presence and update state.

## 9. Server Implementation Locations

```text
server/net/frame.h/.cpp            # frame header, BF/scan/inference data headers, OutFrame, encode/decode
server/net/control_worker.h/.cpp   # IControlService + single-threaded command execution
server/net/session.h/.cpp          # single-connection read/write, priority write queue, JSON control
server/net/frame_publisher.h/.cpp  # thread-safe bridge from DSP/scan/inference threads to Session
server/net/asio_server.h/.cpp      # single-port acceptor, io_context, lifecycle
server/server_core.h/.cpp          # algorithm/configuration/command execution, publishes BF/scan/inference frames
server/update/update_server.h/.cpp # update upload protocol server (port 8081)
server/update/update_manager.h/.cpp # update state, staging, verification/apply launcher
server/update/sha256.h/.cpp        # SHA-256 for model and update verification
tools/update-tool/main.cpp         # C++ update helper (JSON/SHA-256/config checks, state writer)
scripts/runtime/update/apply_update.sh # independent updater orchestration; calls beamedge-update-tool
server/test/mock_control_service.h  # mock control service
server/test/mock_server.cpp         # board-less mock server
server/test/net_tests.cpp           # frame encode/decode + loopback control/data tests
```

Asio: `3rdparty/asio`, Standalone Asio 1.30.2, Boost Software License.

## 10. Build and Integration Testing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target beamedge_mock_server beamedge_net_tests
ctest --test-dir build -R beamedge_net_tests --output-on-failure
./build/beamedge_mock_server --bind 127.0.0.1 --port 18080 --rate 2
```

The mock server supports the core control commands and synthetic BF/scan data, does not depend on FPGA/RKNN, and can run on Windows/Linux hosts, which facilitates client integration testing.

## 11. Server Update Protocol (port 8081)

### 11.1 Port and Connection Setup

- The update listener binds `0.0.0.0:<update-port>` (default `8081`, configured by `update-port` in `configs/server_config.json`).
- The listener starts only when `update-port > 0` and `update-token` is non-empty.
- Update frames use the same 40-byte frame format as section 2. The maximum inbound frame payload on this port is the protocol maximum `8388608` bytes.
- One upload connection is processed at a time.
- Before uploading, the client must call `update_prepare` on the control port (`8080`) with the static token. This stops all signal processing and sets the update state to `prepared`.

### 11.2 Messages

| Value | Message | Direction | Payload |
| ---: | :--- | :--- | :--- |
| `0x0010` | `UPDATE_HELLO` | client → server | JSON `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}` |
| `0x0011` | `UPDATE_READY` | server → client | JSON `{"ok":true,"resume_offset":"<n>","chunk_size":"<n>"}` or `{"ok":false,"error":"<code>","info":"..."}` |
| `0x0012` | `UPDATE_CHUNK` | client → server | binary chunk; frame `sequence` is the absolute byte offset in the package |
| `0x0013` | `UPDATE_ACK` | server → client | JSON `{"ok":true,"received":"<n>"}` or `{"ok":false,"error":"chunk_failed","info":"..."}` |
| `0x0014` | `UPDATE_FINISH` | client → server | JSON `{}` |
| `0x0015` | `UPDATE_RESULT` | server → client | JSON `{"ok":true,"state":"applying","info":"..."}` or `{"ok":false,"state":"failed","error":"<code>","info":"..."}` |

Numeric fields inside update JSON messages are decimal strings. Unlike control responses, update error fields are symbolic strings (`error`), not numeric control error codes. `UPDATE_READY` and `UPDATE_RESULT` use `request_id` `0`; `UPDATE_ACK` echoes the `request_id` of the acknowledged `UPDATE_CHUNK` frame.

### 11.3 Upload Sequence and Error Responses

1. Connect to the update port and send `UPDATE_HELLO` as the first frame.
   - `token`: required static token.
   - `size`: required package size in bytes; `1 <= size <= 67108864` (64 MiB).
   - `sha256`: required 64 hexadecimal characters; case-insensitive input is normalized to lowercase.
   - Server response on success: `UPDATE_READY` with `ok:true`, `resume_offset` and `chunk_size` (`"1048576"`, 1 MiB suggested). Frame `request_id` is `0`.
   - Server response on error: `UPDATE_READY` with `ok:false`, `error` and `info`, where `error` is `invalid_json`, `invalid_params` or `begin_upload_failed`.
2. Send one or more `UPDATE_CHUNK` frames starting at `resume_offset`.
   - Frame `sequence` must equal the total number of bytes already stored by the server.
   - The payload must be non-empty, must not exceed the remaining announced package size, and must not exceed the maximum frame payload.
   - On each accepted chunk the server replies `UPDATE_ACK` with the same `request_id`, `ok:true` and `received` set to the new total received byte count.
   - On error the server replies `UPDATE_ACK` with `ok:false`, `error:"chunk_failed"`, `info` detail and closes the connection. Possible `info` values include `unexpected chunk offset`, `chunk exceeds package size`, `empty chunk` and `no active upload`.
3. Resume after a dropped connection:
   - Reconnect to the update port and send the same `UPDATE_HELLO` (`token`, `size`, `sha256`).
   - When the current state is `receiving`, the staged metadata matches `sha256` and `size`, and the staged file is not larger than `size`, `UPDATE_READY.resume_offset` returns the bytes already stored and the upload continues from that offset.
   - Otherwise staging is truncated and `resume_offset` is `0`.
4. Send `UPDATE_FINISH` with payload `{}`. The token from `UPDATE_HELLO` is used for the upload session; the finish payload is otherwise ignored.
   - Failure response: `UPDATE_RESULT` with `ok:false`, `state:"failed"`, `error:"verify_failed"` and `info` detail. This includes received size mismatch and verification failure.
   - Success response: `UPDATE_RESULT` with `ok:true`, `state:"applying"` and `info` (verification output). The server then closes the update connection and launches the updater.
5. Unexpected frame handling:
   - If the first frame is not `UPDATE_HELLO`, the server sends `UPDATE_RESULT` with `ok:false`, `state:"failed"`, `error:"unexpected_frame"`, `info:"expected UPDATE_HELLO"` and closes the connection.
   - After a valid hello, a frame other than `UPDATE_CHUNK` or `UPDATE_FINISH` produces `UPDATE_RESULT` with `ok:false`, `state:"failed"`, `error:"unexpected_frame"`, `info:"expected UPDATE_CHUNK or UPDATE_FINISH"` and closes the connection.

Staging files on the board:

- `beamedge/.update/package.tar.gz`: received package.
- `beamedge/.update/package.meta`: staged `sha256 size`.
- `beamedge/update_state.json`: persistent update state.

### 11.4 Verification and Installation

On `UPDATE_FINISH` the server enters `verifying` and runs:

```bash
bash ./scripts/update/apply_update.sh --verify \
  --package .update/package.tar.gz --sha256 <sha256>
```

Verification checks:

- SHA-256 of the received tarball matches the `sha256` from `UPDATE_HELLO`.
- Every archive entry is under `beamedge/`, contains no `..` path escape, and includes `beamedge/server`, `beamedge/version.json`, `beamedge/scripts/update/apply_update.sh`, `beamedge/scripts/update/beamedge-update-tool`, `beamedge/scripts/runtime/run_server.sh`, `beamedge/scripts/setup/beamedge-server.service.template`, `beamedge/xdma.ko`, plus files under `beamedge/fftw3/` and `beamedge/rknpu2/`.
- `beamedge/version.json` is valid JSON with a parseable `version`, `arch` equal to `aarch64`, and `kernel_vermagic`.
- `kernel_vermagic` matches the installed value when known (installed `version.json`, or extracted from installed `xdma.ko`).
- Only `configs/hardware/fpga_config.json` is compared with the installed file. Both files are parsed as JSON and compared by key/value semantics; whitespace, newlines, indentation, formatting and object key order are ignored. The file is the only hardware-linked config; all other config files are not checked and are not replaced. A missing, invalid or different `fpga_config.json` rejects both upgrades and downgrades unless `update_prepare` was called with `force`; in force mode the package config is still validated as JSON and is installed during apply.

On success the server launches the independent updater (`beamedge/scripts/update/apply_update.sh --apply`) detached, returns `UPDATE_RESULT {"ok":true,"state":"applying",...}`, and closes the update connection. When the server runs under systemd, the updater is started as a separate transient systemd unit so it survives stopping `beamedge-server.service`; manual starts use `setsid` or `nohup`. The updater:

- Re-verifies the package and holds `.update/lock`.
- Uses systemd mode when `beamedge-server.service` is active; otherwise uses manual mode with `/run/beamedge.pid` or a matching `server --server-config` process and restarts via `scripts/runtime/run_server.sh`.
- Backs up the current `beamedge/server`, `beamedge/version.json`, the updater files `scripts/update/apply_update.sh` and `scripts/update/beamedge-update-tool`, `scripts/runtime/run_server.sh`, `xdma.ko`, `fftw3/` and `rknpu2/` (and `configs/hardware/fpga_config.json` in force mode); in systemd mode, if the rendered service unit template differs from `/etc/systemd/system/beamedge-server.service`, also backs up the installed unit. Stops the server, atomically replaces the files and directories; if the service unit needs refreshing, atomically replaces it and runs `systemctl daemon-reload` (identical units are skipped, `systemctl enable/disable` is not run and drop-ins are not modified); then starts the server and waits up to 20 seconds for a health check (service/PID alive and control port accepting TCP connections).
- In force mode, if the Xilinx PCIe device is not enumerated, attempts `/sys/bus/pci/rescan` before starting the server. If PCIe cannot be enumerated or the health check fails, records the forced update as applied and reboots when `beamedge-server.service` is enabled; the new server starts after reboot.
- Rolls back to the backed-up files and service unit (reloading systemd) and restarts the old version if replacement or health check fails in normal mode.
- Writes the final state to `beamedge/update_state.json`.

Full upgrade/downgrade flow and rollback details: [Update Flow](update_flow.md).

### 11.5 Update Status and States

`update_status` returns the state fields listed in section 4.6.5. The state values are:

| State | Meaning |
| :--- | :--- |
| `idle` | no update in progress |
| `prepared` | signal processing stopped; waiting for upload on port `8081` |
| `receiving` | receiving or resuming package chunks |
| `verifying` | running SHA-256, archive, version and hardware-config checks |
| `applying` | updater launched; stopping/replacing/restarting server |
| `success` | new server started and passed the health check |
| `failed` | preparation, upload or verification failed |
| `rolled_back` | new server failed health check or replacement; old version restored |

The state file records `state`, `from_version`, `to_version`, `message` and `updated_at`; it persists across server restarts.

### 11.6 `beamedge/version.json`

```json
{
    "name": "beamedge-server",
    "version": "1.0.0",
    "arch": "aarch64",
    "protocol_version": 1,
    "kernel_vermagic": "4.19.232 SMP mod_unload aarch64"
}
```

| Field | Description |
| :--- | :--- |
| `name` | package name, `beamedge-server` |
| `version` | release version reported by `ack` and `get_status` |
| `arch` | target architecture, must be `aarch64` |
| `protocol_version` | network protocol version, `1` |
| `kernel_vermagic` | kernel vermagic of the packaged `xdma.ko` |

`version` is the release version string and is reported in `ack.server_version` and `get_status.server_version`. Upgrade and downgrade compatibility is determined by `arch`, `kernel_vermagic` and `configs/hardware/fpga_config.json`.

### 11.7 Authentication and Integrity

- Authentication uses the static token `update-token` in `configs/server_config.json`. The shipped config uses `beamedge-update`; change it on the board and in the client before deployment.
- An empty token disables the update listener and update commands.
- Integrity uses SHA-256 only. Packages are not encrypted or signed; the client supplies the expected SHA-256 from the release `SHA256SUMS.txt`.
- Package size limit is 64 MiB; suggested upload chunk size is 1 MiB.

## 12. Model Update (port 8080)

Model updates use control commands and binary `MODEL_DATA` frames on the control port, independently of server updates. All model commands require `params.token`; they are rejected with error `8` while a server update is active.

### 12.1 Flow

1. Send `model_update_begin` with `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}`.
   - `size` must be `1..268435456` bytes (256 MiB).
   - `sha256` is 64 hexadecimal characters (case-insensitive).
   - The server opens `<model_path>.tmp` next to the model path configured by `rknn-model.path` in `configs/rknn_config.json`, truncating any existing temp file.
   - Response `params`: `{"restart_required":"1"}`.
2. Send one or more `MODEL_DATA` frames (`0x0006`) with raw file chunks as payload.
   - Use the same connection.
   - Total payload bytes must equal `size`; each frame payload is also limited by the control port `max-payload-bytes`.
   - `MODEL_DATA` frames produce no control response. If data arrives without an active upload, exceeds the announced size, or cannot be written, the server closes the connection.
   - `model_update_begin`/`end`/`abort` are control commands and may be sent on the same connection between chunks when needed.
3. Send `model_update_end` with `{"token":"..."}`.
   - The server verifies the received byte count equals `size` and the SHA-256 matches.
   - On success it atomically renames the temp file to the model path and returns `{"model_path":"...","restart_required":"1"}`.
   - On mismatch or failure the temp file is removed and error `3` (size/SHA mismatch) or `6` (rename failure) is returned.
4. `model_update_abort` with `{"token":"..."}` closes the upload, removes the temp file and returns `ok:true` with empty `params`.

### 12.2 `MODEL_DATA` Frame

| Field | Value |
| :--- | :--- |
| Frame type | `0x0006` |
| Port | control port (`8080`) |
| Direction | client → server |
| Payload | raw model file bytes |
| `request_id` / `sequence` | not used for model data; send `0` |

The new model takes effect after the server restarts (`restart_required` is `"1"`).

## 13. Array and FIR Configuration Commands

`configs/array_config.json` and `configs/fir_config.json` are persisted on the board and do not participate in server update compatibility checks (only `configs/hardware/fpga_config.json` is checked). Changes are written to disk atomically and take effect on the next server start.

### 13.1 Array Configuration

- `get_array_config` returns the current saved file content in `params.array_config` (same JSON schema as `configs/array_config.json`). It is allowed while a server update is active.
- `set_array_config` accepts `params.array_config` with the full JSON object, validates the array geometry with the same `BeamFormingArray` rules used at startup, and atomically writes `configs/array_config.json`. The running beamformer is not restarted; the result contains `"effective":"next_start"`. See `configs/array_config.json` for the `beam_forming_array` schema.

### 13.2 FIR Configuration

- `configs/fir_config.json` contains `length`, `minimum-length` and `description`. Only `length` is configurable.
- The maximum length is provided by the hardware and reported in `ack.params.limits.fir_max_length`; the minimum is `fir_min_length`. `set_fir_config` accepts `{"length":"<n>"}` (or `{"fir_config":{"length":"<n>"}}`).
- `length` must be a power of two within `[fir_min_length, fir_max_length]`; with the default hardware the valid values are `16, 32, 64, 128, 256, 512`. The same validation is enforced when the server loads `fir_config.json` at startup.
- On success the server updates only `length`, preserves the other fields, atomically writes `configs/fir_config.json`, does not restart the beamformer, and returns `length` plus `"effective":"next_start"`.
- Invalid values return error `3`.

---

_Shixuan Liu 2025_
