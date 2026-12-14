# VUPRS 网络通信协议

[← 返回项目主页](./README_cn.md)

<a href="./protocol_cmd.md">English</a> &nbsp;|&nbsp; <b>简体中文</b>

> 协议版本: 1  
> 传输: TCP, 控制端口 8080 + 升级端口 8081, little-endian  
> 实现: `server/net/` (Asio 1.30.2, Standalone)  
> 说明: 旧版 `[HEADER]/[TAILER]` 轮询协议已移除, 本文是唯一协议.

## 1. 传输模型

- TCP 单端口, 默认 `8080`.
- 同时只维护一个客户端; 新连接替换旧连接.
- 每帧 = 40 字节固定头 + `payload_bytes` 字节 payload.
- 客户端发送控制请求; 服务端返回控制响应并主动推送 BF/扫描/推理数据.
- 不再有 `get_bf/get_scan` 轮询.
- 控制响应优先于数据帧发送; 同一时刻只有一个写者, 帧不会穿插.
- 服务器可执行文件升级使用独立 TCP 端口 (默认 `8081`), 帧格式相同; 详见第 11~13 节.

## 2. 帧格式

| 偏移 | 大小 | 字段 | 说明 |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `magic` | 字节 `"VUPR"` |
| 4 | 2 | `version` | `1` |
| 6 | 2 | `type` | 消息类型 |
| 8 | 4 | `flags` | 保留, 当前 0 |
| 12 | 4 | `payload_bytes` | payload 长度, 最大 8 MB (可配置) |
| 16 | 4 | `request_id` | 控制请求/响应配对; 数据帧为 0 |
| 20 | 4 | `reserved` | 0 |
| 24 | 8 | `sequence` | 数据帧序号; 控制帧为 0; `UPDATE_CHUNK` 中表示文件字节偏移 |
| 32 | 8 | `timestamp_ns` | 服务器发送时间 (UTC 纳秒) |

服务端和客户端都先读满 40 字节, 再按 `payload_bytes` 读取 payload; 不搜索尾标记.

## 3. 消息类型

| 值 | 类型 | 方向 | payload |
| ---: | :--- | :--- | :--- |
| `0x0001` | `CONTROL_REQUEST` | 客户端 → 服务端 | JSON |
| `0x0002` | `CONTROL_RESPONSE` | 服务端 → 客户端 | JSON |
| `0x0003` | `BF_DATA` | 服务端 → 客户端 | 二进制 |
| `0x0004` | `SCAN_DATA` | 服务端 → 客户端 | 二进制 |
| `0x0005` | `INFERENCE_DATA` | 服务端 → 客户端 | 二进制 |
| `0x0006` | `MODEL_DATA` | 客户端 → 服务端 (8080) | 模型二进制分块 |
| `0x0010` | `UPDATE_HELLO` | 客户端 → 服务端 (8081) | JSON |
| `0x0011` | `UPDATE_READY` | 服务端 → 客户端 (8081) | JSON |
| `0x0012` | `UPDATE_CHUNK` | 客户端 → 服务端 (8081) | 二进制, `sequence` = 文件偏移 |
| `0x0013` | `UPDATE_ACK` | 服务端 → 客户端 (8081) | JSON |
| `0x0014` | `UPDATE_FINISH` | 客户端 → 服务端 (8081) | JSON |
| `0x0015` | `UPDATE_RESULT` | 服务端 → 客户端 (8081) | JSON |

magic/version 错误, 未知类型, 方向错误, payload 超限时会关闭连接. `MODEL_DATA` 只在控制端口接受; `UPDATE_*` 只在升级端口使用.

## 4. 控制协议

请求:

```json
{"cmd":"start","params":{}}
```

响应:

```json
{"ok":true,"cmd":"start","error":0,"info":"","params":{}}
```

错误码:

| code | 含义 |
| ---: | :--- |
| 0 | 成功 |
| 1 | JSON 格式错误 |
| 2 | 未知命令 |
| 3 | 参数非法 |
| 4 | 设备/算法未就绪 |
| 5 | 忙 (控制队列满) |
| 6 | 内部错误 |
| 7 | 未授权 (升级 token 错误) |
| 8 | 正在升级 |

命令:

| 命令 | params | 说明 |
| :--- | :--- | :--- |
| `ack` | `{}` | 协议版本, 服务器版本, 能力, 推理 tensor 长度 |
| `ping` | `{}` | 心跳, 返回 `server_time_ns` |
| `start` | `{}` | 启动波束形成器 |
| `stop` | `{}` | 停止波束形成器 |
| `reset` | `{}` | 停止后按当前配置重启 |
| `change_beamformer` | `{"beamformer":"mvdr"}` | `mvdr/cbf/dcrcb/no_bf` (`no_bf` 直通输出通道 0 原始采样) |
| `redirect` | `{"alt":"44.32","az":"-121.34"}` | 修改指向 |
| `change_algorithm_parameters` | 部分字段 | 修改并重启 |
| `read_algorithm_parameters` | `{}` | 读取参数 |
| `enable_scan` | `{"points":"70","alt_min":"15.0","algorithm":"mvdr_dl"}` | 开启扫描并推送扫描帧 |
| `disable_scan` | `{}` | 关闭扫描 |
| `get_status` | `{}` | 运行/连接/推理/扫描状态, 推理 tensor 长度 |
| `get_array_config` | `{}` | 返回已保存的 `array_config.json` (`params.array_config`) |
| `set_array_config` | `{"array_config":{...}}` | 校验并持久化 `configs/array_config.json`; 下次启动生效 |
| `update_prepare` | `{"token":"..."}` | 停止信号处理并进入升级状态; 返回 `update_port`, `current_version`, `max_chunk_bytes` |
| `update_cancel` | `{"token":"..."}` | 取消待执行的升级 (applying 阶段不允许) |
| `update_status` | `{}` | 返回升级 `state`, `from_version`, `to_version`, `message`, `updated_at`, `current_version` |
| `model_update_begin` | `{"token":"...","size":"...","sha256":"..."}` | 开始模型文件上传; 返回 `restart_required` |
| `model_update_end` | `{"token":"..."}` | 校验大小/SHA-256 并替换模型文件; 返回 `model_path`, `restart_required` |
| `model_update_abort` | `{"token":"..."}` | 取消模型上传并删除临时文件 |

所有数值参数仍使用 JSON 字符串. `enable_scan` 可选 `algorithm` (`"mvdr_dl"` 默认, 或 `"cbf"`). MVDR-DL 在求解失败时逐频点回退 CBF. `get_status` 通过 `scan_algorithm` 返回当前值.

`ack` 和 `get_status` 的 `params` 返回 `inference_tensor_length` (元素个数, 未就绪为 `0`) 和 `inference_format` (`"q31"`). 客户端应在接收推理数据前查询该长度.

`ack.server_version` 从 `vuprs/version.json` 的 `version` 读取. `get_status` 还会返回 `server_version` 和 `update_state`.

升级和模型更新命令要求 `params.token` 与 `configs/server_config.json` 中的 `update-token` 一致; token 为空时禁用升级. token 缺失或错误返回错误码 `7`. 升级进行中 (`prepared`, `receiving`, `verifying`, `applying`) 只接受 `ack`, `get_status`, `update_status`, `update_cancel` 和 `get_array_config`, 其他命令返回错误码 `8`.

`ping` 是客户端心跳命令. 它在网络线程中立即回复, 不会排在 `start/stop` 等控制命令之后, 响应示例:

```json
{"ok":true,"cmd":"ping","error":0,"info":"","params":{"server_time_ns":"1765180800123456789"}}
```

客户端应周期性发送 `ping` (例如每 2 秒一次), 连续多次未收到或延迟过大时视为连接异常并重连. 服务端不主动发送心跳.

## 5. BF_DATA

payload 前 32 字节为数据头, 随后是 `sample_count` 个 little-endian `int32` Q16.16 采样:

| 偏移 | 大小 | 字段 |
| ---: | ---: | :--- |
| 0 | 4 | `sample_rate_millihz` (Hz × 1000) |
| 4 | 4 | `sample_count` |
| 8 | 4 | `sample_format`: `1 = int32 Q16.16` |
| 12 | 20 | reserved |

- `sequence` 每个 BF 帧递增, 客户端据此检测丢帧.
- 推理结果不再放在 BF 头中, 由 `INFERENCE_DATA` 独立推送.
- 服务端在波束形成器运行且数据客户端存在时推送.

## 6. SCAN_DATA

payload 前 32 字节为数据头, 随后是 `data_points` 个 little-endian `uint16` 能量值:

| 偏移 | 大小 | 字段 |
| ---: | ---: | :--- |
| 0 | 4 | `points_half` (斐波那契点半数量) |
| 4 | 4 | `data_points` (实际点数) |
| 8 | 4 | `sample_rate_millihz` |
| 12 | 4 | `alt_min_mdeg` (度 × 1000) |
| 16 | 4 | `min_power_mdb` (dB × 1000) |
| 20 | 4 | `max_power_mdb` (dB × 1000) |
| 24 | 4 | `scan_format`: `1 = uint16 min-max normalized` |
| 28 | 4 | reserved |

客户端用 `points_half/alt_min_mdeg` 生成同一套斐波那契网格, 用 `data_points` 校验长度, 用 `min/max_power_mdb` 还原 dB:

```text
power_dB = min_power_mdb/1000 + (raw / 65535.0) * (max_power_mdb - min_power_mdb)/1000
```

扫描帧只在 `enable_scan` 后推送; `disable_scan` 后停止.

## 7. INFERENCE_DATA

payload 前 32 字节为数据头, 随后是 `tensor_length` 个 little-endian `int32` Q31 元素:

| 偏移 | 大小 | 字段 |
| ---: | ---: | :--- |
| 0 | 4 | `tensor_length` (元素个数) |
| 4 | 4 | `data_format`: `1 = int32 Q31` |
| 8 | 24 | reserved |

- 推理结果 tensor 的 Q31 值按 `int32 / 2^31` 解码.
- 服务端先将输出 tensor 按 `max(abs(tensor))` 归一化再转 Q31; 归一化前幅值由模型输出决定.
- 每个推理帧的 `tensor_length` 必须等于查询得到的 `inference_tensor_length`.
- `sequence` 每个推理帧递增, 客户端据此检测丢帧.
- 服务端在推理可用, 波束形成器运行且数据客户端存在时, 以不超过 `INFERENCE_MAX_RATE_HZ` (当前 10 Hz) 的频率推送.

## 8. 发送与背压

- 单连接单写者; 控制响应优先, 数据帧其次.
- 数据队列默认 64 帧; 满时丢最旧帧, 客户端通过 `sequence` 缺口检测.
- 控制响应队列默认 16; 满时关闭连接.
- 新客户端连接替换旧客户端.
- `get_status` 返回运行状态, 连接状态, 推理是否可用等; 队列深度/丢帧统计可按需扩展.
- 控制命令在独立 worker 线程串行执行, `start/stop` 不会阻塞网络读写. `ping` 例外: 它在网络线程直接回复.

## 9. 服务端实现位置

```text
server/net/frame.h/.cpp            # 帧头, BF/扫描/推理数据头, OutFrame, 编解码
server/net/control_worker.h/.cpp   # IControlService + 单线程命令执行
server/net/session.h/.cpp          # 单连接读写, 优先级写队列, JSON 控制
server/net/frame_publisher.h/.cpp  # DSP/扫描/推理线程 -> Session 的线程安全桥
server/net/asio_server.h/.cpp      # 单端口 acceptor, io_context, 生命周期
server/server_core.h/.cpp          # 算法/配置/命令执行, 发布 BF/扫描/推理帧
server/update/update_server.h/.cpp # 升级上传协议服务 (端口 8081)
server/update/update_manager.h/.cpp # 升级状态, staging, 校验与 apply 启动
server/update/sha256.h/.cpp        # 模型上传 SHA-256 校验
tools/update-tool/main.cpp         # C++ 升级辅助工具 (JSON/SHA-256/配置校验与状态写入)
scripts/runtime/update/apply_update.sh # 独立升级编排脚本, 调用 vuprs-update-tool
server/test/mock_control_service.h  # mock 控制服务
server/test/mock_server.cpp         # 无板卡 mock server
server/test/net_tests.cpp           # 帧编解码 + loopback 控制/数据测试
```

Asio: `3rdparty/asio`, Standalone Asio 1.30.2, Boost Software License.

## 10. 构建与联调

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target vuprs_mock_server vuprs_net_tests
ctest --test-dir build -R vuprs_net_tests --output-on-failure
./build/vuprs_mock_server --bind 127.0.0.1 --port 18080 --rate 2
```

mock server 支持控制命令和合成 BF/扫描数据, 不依赖 FPGA/RKNN, 可在 Windows/Linux 主机运行, 便于客户端联调.

## 11. 服务器升级协议 (端口 8081)

服务器升级由客户端发送到独立 TCP 端口 (默认 `8081`, 由
`configs/server_config.json` 的 `update-port` 配置). 帧格式与 40 字节帧头
相同.

客户端必须先在 `8080` 端口调用 `update_prepare` 并携带静态 token. 该命令
会停止所有信号处理 (波束形成线程, 扫描, 推理, FPGA ADC/FIR/CBUF/DMA/predelay)
并使服务器进入 `prepared` 状态.

### 11.1 消息

| 消息 | 方向 | payload |
| :--- | :--- | :--- |
| `UPDATE_HELLO` | 客户端 → 服务端 | JSON `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}` |
| `UPDATE_READY` | 服务端 → 客户端 | JSON `{"ok":true,"resume_offset":"<n>","chunk_size":"<n>"}` 或 `{"ok":false,"error":"...","info":"..."}` |
| `UPDATE_CHUNK` | 客户端 → 服务端 | 二进制分块; `header.sequence` 为包内字节偏移 |
| `UPDATE_ACK` | 服务端 → 客户端 | JSON `{"ok":true,"received":"<n>"}` 或 `{"ok":false,"error":"...","info":"..."}` |
| `UPDATE_FINISH` | 客户端 → 服务端 | JSON `{}` |
| `UPDATE_RESULT` | 服务端 → 客户端 | JSON `{"ok":true,"state":"applying","info":"..."}` 或 `{"ok":false,"state":"failed","error":"...","info":"..."}` |

分块偏移必须等于已接收字节数; 分块不能超过声明的包大小或帧 payload 上限.
服务端建议 `chunk_size` 为 1 MB.

如果上传过程中连接中断, 重新连接 `8081` 并发送相同的 `UPDATE_HELLO`; 当
`sha256` 和 `size` 与已暂存文件匹配时, `UPDATE_READY.resume_offset` 返回已接收
字节数.

### 11.2 校验与安装

收到 `UPDATE_FINISH` 后, 服务端会校验:

- 已接收 tar 包的 SHA-256 与 `UPDATE_HELLO` 中一致;
- tar 包内所有路径都在 `vuprs/` 下, 且包含 `vuprs/server` 和
  `vuprs/version.json`;
- `version.json` 中包含合法的 `version`, `min_version`, `arch` (`aarch64`) 和
  `kernel_vermagic`;
- 已安装版本信息存在时, `kernel_vermagic` 必须一致;
- 只校验 `configs/hardware/fpga_config.json`: 将板端文件与包内文件分别按 JSON
  解析后比较键值语义, 忽略空白, 换行, 缩进格式和对象 key 顺序. 这是唯一与硬件
  绑定的配置, 其余配置不校验, 也不会在升级时替换. `fpga_config.json` 缺失,
  非法或不一致会同时拒绝升级和降级;
- 降级 (`target.version < current.version`) 时要求
  `target.version >= current.min_version`.

校验通过后, 服务端启动独立升级脚本
(`vuprs/scripts/update/apply_update.sh`) 并返回
`UPDATE_RESULT {"ok":true,"state":"applying"}`, 随后连接断开并重启服务器.
客户端应重新连接 `8080` 端口并查询 `update_status`.

校验失败时, 服务端返回 `UPDATE_RESULT {"ok":false,"state":"failed",...}` 并保持
运行在升级状态; 客户端可以在 `8080` 端口调用 `update_cancel` (或修复后重新
`update_prepare` 再发送).

升级脚本:

- 只替换 `vuprs/server` 和 `vuprs/version.json`; 不替换 configs, model,
  `xdma.ko`, `fftw3` 和 `rknpu2`;
- 停止当前服务器 (如果 systemd 服务处于活动状态则用 systemctl, 否则使用
  `/run/vuprs.pid` 或匹配的 server 进程);
- 备份当前的 `server` 和 `version.json`, 原子替换, 启动服务器并做健康检查;
- 新服务器健康检查失败时恢复到备份并重启旧版本;
- 将结果写入 `vuprs/update_state.json`.

`update_status` 状态值: `idle`, `prepared`, `receiving`, `verifying`,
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

`min_version` 是当前版本允许降级到的最低版本. 目标版本更高时允许升级;
降级要求 `target.version >= installed min_version`.

### 11.4 认证与完整性

认证使用 `server_config.json` 中的静态 token (`update-token`). 发布包默认
token 为 `vuprs-update`, 部署前请在板端和客户端修改. 完整性只使用 SHA-256,
不加密也不使用包签名. 客户端传入期望的 SHA-256 (来自发布包 `SHA256SUMS.txt`).

## 12. 模型更新 (端口 8080)

模型文件通过控制端口上的控制命令和二进制 `MODEL_DATA` 帧更新, 独立于服务器
升级. 所有模型命令都要求 `params.token`.

1. 发送 `model_update_begin`, 参数
   `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}`. 服务端在配置的
   模型路径旁边创建临时文件 (`configs/rknn_config.json` →
   `rknn-model.path`). 响应包含 `"restart_required":"1"`.
2. 在同一连接上发送一个或多个 `MODEL_DATA` 帧 (`0x0006`, payload 为原始文件
   字节). 总字节数必须等于 `size`. 被拒绝的分块会关闭连接.
3. 发送 `model_update_end`, 参数 `{"token":"..."}`. 服务端校验接收大小和
   SHA-256, 原子替换模型文件, 返回
   `{"model_path":"...","restart_required":"1"}`.
4. `model_update_abort` 删除临时文件并取消正在进行的上传.

新模型在服务器重启后生效.

## 13. 阵列配置命令

`array_config.json` 持久化在板端, 不参与升级兼容性校验 (升级只校验
`configs/hardware/fpga_config.json`).

- `get_array_config` 在 `params.array_config` 中返回当前保存的文件内容
  (schema 与 `configs/array_config.json` 相同).
- `set_array_config` 接收 `params.array_config` 完整 JSON 对象, 使用与启动时
  相同的规则校验阵列几何, 并原子写入 `configs/array_config.json`. 不会重启
  正在运行的波束形成器; 结果包含 `"effective":"next_start"`, 新几何在下次
  服务器启动时生效.

---

_Shixuan Liu 2025_
