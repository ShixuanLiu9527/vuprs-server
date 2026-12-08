# VUPRS Network Communication Protocol

[← Back to home](../README.md)

<b>English</b> &nbsp;|&nbsp; <a href="./protocol_cmd_cn.md">简体中文</a>

> Protocol version: 1  
> Transport: TCP, single port, little-endian  
> Implementation: `server/net/` (Asio 1.30.2, Standalone)  
> Note: The legacy `[HEADER]/[TAILER]` polling protocol has been removed; this document is the only protocol.

## 1. Transport Model

- TCP single port, default `8080`.
- Only one client is maintained at a time; a new connection replaces the old one.
- Each frame = 40-byte fixed header + `payload_bytes` bytes of payload.
- The client sends control requests; the server returns control responses and actively pushes BF/scan/inference data.
- There is no more `get_bf/get_scan` polling.
- Control responses are sent before data frames; there is only one writer at any time, so frames never interleave.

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
| 24 | 8 | `sequence` | data frame sequence number; 0 for control frames |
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

The connection is closed when the magic/version is wrong, the type is unknown, the direction is wrong, or the payload exceeds the limit.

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

All numeric parameters still use JSON strings. `enable_scan` accepts an optional `algorithm` (`"mvdr_dl"` by default, or `"cbf"`). MVDR-DL falls back to CBF per bin when the loaded solve fails. `get_status` reports the active value as `scan_algorithm`.

The `params` of `ack` and `get_status` return `inference_tensor_length` (element count, `0` when not ready) and `inference_format` (`"q31"`). Clients should query this length before receiving inference data.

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

---

_Shixuan Liu 2025_
