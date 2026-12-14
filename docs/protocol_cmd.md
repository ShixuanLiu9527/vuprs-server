# VUPRS Network Communication Protocol

[← Back to home](../README.md)

<b>English</b> &nbsp;|&nbsp; <a href="./protocol_cmd_cn.md">简体中文</a>

> Protocol version: 1  
> Transport: TCP, control port 8080 + update port 8081, little-endian  
> Implementation: `server/net/` (Asio 1.30.2, Standalone)  
> Note: The legacy `[HEADER]/[TAILER]` polling protocol has been removed; this document is the only protocol.

## 1. Transport Model

- TCP single port, default `8080`.
- Only one client is maintained at a time; a new connection replaces the old one.
- Each frame = 40-byte fixed header + `payload_bytes` bytes of payload.
- The client sends control requests; the server returns control responses and actively pushes BF/scan/inference data.
- There is no more `get_bf/get_scan` polling.
- Control responses are sent before data frames; there is only one writer at any time, so frames never interleave.
- Server binary updates use a separate TCP port (default `8081`) with the same 40-byte frame format; see sections 11-13.

## 2. Frame Format

| Offset | Size | Field | Description |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `magic` | bytes `"VUPR"` |
| 4 | 2 | `version` | `1` |
| 6 | 2 | `type` | message type |
| 8 | 4 | `flags` | reserved, currently 0 |
| 12 | 4 | `payload_bytes` | payload length, max 8 MB (configurable) |
| 16 | 4 | `request_id` | pairs control requests/responses; 0 for data frames |
| 20 | 4 | `reserved` | 0 |
| 24 | 8 | `sequence` | data frame sequence number; 0 for control frames; for `UPDATE_CHUNK` it carries the file byte offset |
| 32 | 8 | `timestamp_ns` | server send time (UTC nanoseconds) |

Both the server and the client first read a full 40 bytes, then read the payload according to `payload_bytes`; no tail marker is searched for.

## 3. Message Types

| Value | Type | Direction | payload |
| ---: | :--- | :--- | :--- |
| `0x0001` | `CONTROL_REQUEST` | client → server | JSON |
| `0x0002` | `CONTROL_RESPONSE` | server → client | JSON |
| `0x0003` | `BF_DATA` | server → client | binary |
| `0x0004` | `SCAN_DATA` | server → client | binary |
| `0x0005` | `INFERENCE_DATA` | server → client | binary |
| `0x0006` | `MODEL_DATA` | client → server (8080) | binary model chunk |
| `0x0010` | `UPDATE_HELLO` | client → server (8081) | JSON |
| `0x0011` | `UPDATE_READY` | server → client (8081) | JSON |
| `0x0012` | `UPDATE_CHUNK` | client → server (8081) | binary, `sequence` = file offset |
| `0x0013` | `UPDATE_ACK` | server → client (8081) | JSON |
| `0x0014` | `UPDATE_FINISH` | client → server (8081) | JSON |
| `0x0015` | `UPDATE_RESULT` | server → client (8081) | JSON |

The connection is closed when the magic/version is wrong, the type is unknown, the direction is wrong, or the payload exceeds the limit. `MODEL_DATA` is only accepted on the control port; `UPDATE_*` messages are only used on the update port.

## 4. Control Protocol

Request:

```json
{"cmd":"start","params":{}}
```

Response:

```json
{"ok":true,"cmd":"start","error":0,"info":"","params":{}}
```

Error codes:

| code | Meaning |
| ---: | :--- |
| 0 | Success |
| 1 | JSON format error |
| 2 | Unknown command |
| 3 | Invalid parameter |
| 4 | Device/algorithm not ready |
| 5 | Busy (control queue full) |
| 6 | Internal error |
| 7 | Unauthorized (invalid update token) |
| 8 | Update in progress |

Commands:

| Command | params | Description |
| :--- | :--- | :--- |
| `ack` | `{}` | protocol version, server version, capabilities, inference tensor length |
| `ping` | `{}` | heartbeat; returns `server_time_ns` |
| `start` | `{}` | start the beamformer |
| `stop` | `{}` | stop the beamformer |
| `reset` | `{}` | restart with the current configuration after stopping |
| `change_beamformer` | `{"beamformer":"mvdr"}` | `mvdr/cbf/dcrcb/no_bf` (`no_bf` outputs raw channel 0) |
| `redirect` | `{"alt":"44.32","az":"-121.34"}` | change the pointing direction |
| `change_algorithm_parameters` | partial fields | modify and restart |
| `read_algorithm_parameters` | `{}` | read parameters |
| `enable_scan` | `{"points":"70","alt_min":"15.0","algorithm":"mvdr_dl"}` | enable scanning and push scan frames |
| `disable_scan` | `{}` | disable scanning |
| `get_status` | `{}` | running/connection/inference/scan status, inference tensor length |
| `get_array_config` | `{}` | return the saved `array_config.json` as `params.array_config` |
| `set_array_config` | `{"array_config":{...}}` | validate and persist `configs/array_config.json`; takes effect on next server start |
| `update_prepare` | `{"token":"..."}` | stop signal processing and enter the update state; returns `update_port`, `current_version`, `max_chunk_bytes` |
| `update_cancel` | `{"token":"..."}` | cancel a pending update (not allowed while applying) |
| `update_status` | `{}` | return update `state`, `from_version`, `to_version`, `message`, `updated_at`, `current_version` |
| `model_update_begin` | `{"token":"...","size":"...","sha256":"..."}` | start a model file upload; returns `restart_required` |
| `model_update_end` | `{"token":"..."}` | verify size/SHA-256 and replace the model file; returns `model_path`, `restart_required` |
| `model_update_abort` | `{"token":"..."}` | abort the model upload and remove the temporary file |

All numeric parameters still use JSON strings. `enable_scan` accepts an optional `algorithm` (`"mvdr_dl"` by default, or `"cbf"`). MVDR-DL falls back to CBF per bin when the loaded solve fails. `get_status` reports the active value as `scan_algorithm`.

The `params` of `ack` and `get_status` return `inference_tensor_length` (element count, `0` when not ready) and `inference_format` (`"q31"`). Clients should query this length before receiving inference data.

`ack.server_version` is read from `vuprs/version.json` (`version`). `get_status` also returns `server_version` and `update_state`.

Update and model update commands require `params.token` to match `update-token` in `configs/server_config.json`; an empty token disables updates. A missing or wrong token returns error `7`. While an update is active (`prepared`, `receiving`, `verifying` or `applying`), only `ack`, `get_status`, `update_status`, `update_cancel` and `get_array_config` are accepted; other commands return error `8`.

`ping` is the client heartbeat. It is answered immediately on the network thread, not queued behind `start/stop` or other control work, with a response such as:

```json
{"ok":true,"cmd":"ping","error":0,"info":"","params":{"server_time_ns":"1765180800123456789"}}
```

Clients should send `ping` periodically (for example every 2 s) and treat several consecutive missing or late replies as a broken connection, then reconnect. The server does not initiate pings.

## 5. BF_DATA

The first 32 bytes of the payload are the data header, followed by `sample_count` little-endian `int32` Q16.16 samples:

| Offset | Size | Field |
| ---: | ---: | :--- |
| 0 | 4 | `sample_rate_millihz` (Hz × 1000) |
| 4 | 4 | `sample_count` |
| 8 | 4 | `sample_format`: `1 = int32 Q16.16` |
| 12 | 20 | reserved |

- `sequence` increments for each BF frame; clients use it to detect dropped frames.
- Inference results are no longer carried in the BF header; they are pushed separately via `INFERENCE_DATA`.
- The server pushes when the beamformer is running and a data client is present.

## 6. SCAN_DATA

The first 32 bytes of the payload are the data header, followed by `data_points` little-endian `uint16` energy values:

| Offset | Size | Field |
| ---: | ---: | :--- |
| 0 | 4 | `points_half` (half the number of Fibonacci points) |
| 4 | 4 | `data_points` (actual number of points) |
| 8 | 4 | `sample_rate_millihz` |
| 12 | 4 | `alt_min_mdeg` (degrees × 1000) |
| 16 | 4 | `min_power_mdb` (dB × 1000) |
| 20 | 4 | `max_power_mdb` (dB × 1000) |
| 24 | 4 | `scan_format`: `1 = uint16 min-max normalized` |
| 28 | 4 | reserved |

Clients generate the same Fibonacci grid from `points_half/alt_min_mdeg`, validate the length with `data_points`, and restore dB with `min/max_power_mdb`:

```text
power_dB = min_power_mdb/1000 + (raw / 65535.0) * (max_power_mdb - min_power_mdb)/1000
```

Scan frames are pushed only after `enable_scan` and stop after `disable_scan`.

## 7. INFERENCE_DATA

The first 32 bytes of the payload are the data header, followed by `tensor_length` little-endian `int32` Q31 elements:

| Offset | Size | Field |
| ---: | ---: | :--- |
| 0 | 4 | `tensor_length` (element count) |
| 4 | 4 | `data_format`: `1 = int32 Q31` |
| 8 | 24 | reserved |

- Q31 values of the inference result tensor are decoded as `int32 / 2^31`.
- The server first normalizes the output tensor by `max(abs(tensor))` and then converts it to Q31; the magnitude before normalization is determined by the model output.
- The `tensor_length` of each inference frame must equal the queried `inference_tensor_length`.
- `sequence` increments for each inference frame; clients use it to detect dropped frames.
- The server pushes at a frequency not exceeding `INFERENCE_MAX_RATE_HZ` (currently 10 Hz) when inference is available, the beamformer is running and a data client is present.

## 8. Sending and Backpressure

- Single connection, single writer; control responses take priority, data frames follow.
- The data queue holds 64 frames by default; when full, the oldest frame is dropped and clients detect it via `sequence` gaps.
- The control response queue holds 16 by default; when full, the connection is closed.
- A new client connection replaces the old client.
- `get_status` returns the running state, connection state, inference availability, etc.; queue depth/drop statistics can be extended as needed.
- Control commands are executed serially on a dedicated worker thread, so `start/stop` do not block network reads/writes. `ping` is the exception: it is answered directly on the network thread.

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
server/update/sha256.h/.cpp        # SHA-256 for model upload verification
tools/update-tool/main.cpp         # C++ update helper (JSON/SHA-256/config checks, state writer)
scripts/runtime/update/apply_update.sh # independent updater orchestration; calls vuprs-update-tool
server/test/mock_control_service.h  # mock control service
server/test/mock_server.cpp         # board-less mock server
server/test/net_tests.cpp           # frame encode/decode + loopback control/data tests
```

Asio: `3rdparty/asio`, Standalone Asio 1.30.2, Boost Software License.

## 10. Build and Integration Testing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target vuprs_mock_server vuprs_net_tests
ctest --test-dir build -R vuprs_net_tests --output-on-failure
./build/vuprs_mock_server --bind 127.0.0.1 --port 18080 --rate 2
```

The mock server supports control commands and synthetic BF/scan data, does not depend on FPGA/RKNN, and can run on Windows/Linux hosts, which facilitates client integration testing.

## 11. Server Update Protocol (port 8081)

Server updates are sent by the client to a separate TCP port (default `8081`,
configured by `update-port` in `configs/server_config.json`). Frames use the
same 40-byte header format as the control port.

The client must first call `update_prepare` on port `8080` with the static
token. That command stops all signal processing (beamformer threads, scan,
inference, FPGA ADC/FIR/CBUF/DMA/predelay) and puts the server into the
`prepared` state.

### 11.1 Messages

| Message | Direction | Payload |
| :--- | :--- | :--- |
| `UPDATE_HELLO` | client → server | JSON `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}` |
| `UPDATE_READY` | server → client | JSON `{"ok":true,"resume_offset":"<n>","chunk_size":"<n>"}` or `{"ok":false,"error":"...","info":"..."}` |
| `UPDATE_CHUNK` | client → server | binary chunk; `header.sequence` is the byte offset in the package |
| `UPDATE_ACK` | server → client | JSON `{"ok":true,"received":"<n>"}` or `{"ok":false,"error":"...","info":"..."}` |
| `UPDATE_FINISH` | client → server | JSON `{}` |
| `UPDATE_RESULT` | server → client | JSON `{"ok":true,"state":"applying","info":"..."}` or `{"ok":false,"state":"failed","error":"...","info":"..."}` |

Chunk offsets must equal the number of bytes already received; chunks must not
exceed the announced package size or the frame payload limit. The server
advertises a suggested `chunk_size` of 1 MB.

If the connection is interrupted during upload, reconnect to port `8081` and
send the same `UPDATE_HELLO`; when `sha256` and `size` match the staged file,
`UPDATE_READY.resume_offset` returns the bytes already received.

### 11.2 Verification and installation

On `UPDATE_FINISH` the server verifies:

- SHA-256 of the received tarball matches the `sha256` from `UPDATE_HELLO`;
- the tarball contains only `vuprs/` paths and includes `vuprs/server` and
  `vuprs/version.json`;
- `version.json` has valid `version`, `min_version`, `arch` (`aarch64`) and
  `kernel_vermagic`;
- `kernel_vermagic` matches the installed server when known;
- only `configs/hardware/fpga_config.json` is compared with the installed file
  by parsing both files as JSON and comparing the JSON values (key/value
  semantics); whitespace, newlines, indentation and object key order are
  ignored. This is the only config tied to the hardware; all other configs are
  not checked and are not replaced by the update. A missing, invalid or
  different `fpga_config.json` rejects both upgrades and downgrades;
- for a downgrade (`target.version < current.version`),
  `target.version >= current.min_version`.

On success the server launches the independent updater
(`vuprs/scripts/update/apply_update.sh`) and returns
`UPDATE_RESULT {"ok":true,"state":"applying"}`; the response is followed by
the connection closing and the server restarting. The client should reconnect
to port `8080` and query `update_status`.

On failure the server returns `UPDATE_RESULT {"ok":false,"state":"failed",...}`
and remains running in the update state; the client can call `update_cancel`
on port `8080` (or fix/re-send after `update_prepare`).

The updater:

- replaces only `vuprs/server` and `vuprs/version.json`; configs, model,
  `xdma.ko`, `fftw3` and `rknpu2` are not replaced;
- stops the running server (systemd service if active, otherwise the PID file
  `/run/vuprs.pid` or matching server process);
- backs up the current `server` and `version.json`, atomically replaces them,
  starts the server and waits for the health check;
- rolls back to the backup and restarts the old server if the new server does
  not become healthy;
- records the result in `vuprs/update_state.json`.

`update_status` states: `idle`, `prepared`, `receiving`, `verifying`,
`applying`, `success`, `failed`, `rolled_back`.

### 11.3 `vuprs/version.json`

```json
{
    "name": "vuprs-server",
    "version": "1.0.0",
    "min_version": "1.0.0",
    "arch": "aarch64",
    "protocol_version": 1,
    "kernel_vermagic": "4.19.232 SMP mod_unload aarch64"
}
```

`min_version` is the lowest version the installed release allows downgrading
to. Upgrades are allowed when the target version is newer; downgrades require
`target.version >= installed min_version`.

### 11.4 Authentication and integrity

Authentication is a static token from `server_config.json` (`update-token`).
The shipped config uses the default token `vuprs-update`; change it on the
board and in the client before deployment. Integrity is SHA-256 only; no
encryption or package signature is used. The client supplies the expected
SHA-256 (from the release `SHA256SUMS.txt`).

## 12. Model Update (port 8080)

Model files are updated through control commands and binary `MODEL_DATA`
frames on the control port, independently of server updates. All model
commands require `params.token`.

1. Send `model_update_begin` with
   `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}`. The server opens a
   temporary file next to the configured model path
   (`configs/rknn_config.json` → `rknn-model.path`). Response includes
   `"restart_required":"1"`.
2. Send one or more `MODEL_DATA` frames (`0x0006`, payload is raw file bytes)
   on the same connection. Total bytes must equal `size`. A rejected chunk
   closes the connection.
3. Send `model_update_end` with `{"token":"..."}`. The server verifies the
   received size and SHA-256, atomically replaces the model file and returns
   `{"model_path":"...","restart_required":"1"}`.
4. `model_update_abort` removes the temporary file and cancels an active
   upload.

The new model takes effect after the server restarts.

## 13. Array Configuration Commands

`array_config.json` is persisted on the board and does not participate in
update compatibility checks (only `configs/hardware/fpga_config.json` is
checked).

- `get_array_config` returns the current saved file in
  `params.array_config` (same JSON schema as `configs/array_config.json`).
- `set_array_config` accepts `params.array_config` with the full JSON object,
  validates the array geometry with the same rules as startup, and atomically
  writes `configs/array_config.json`. The running beamformer is not restarted;
  the result contains `"effective":"next_start"`, and the new geometry takes
  effect on the next server start.

---

_Shixuan Liu 2025_
