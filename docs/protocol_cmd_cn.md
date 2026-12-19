# BeamEdge 网络通信协议

[← 返回项目主页](./README_cn.md)

<a href="./protocol_cmd.md">English</a> &nbsp;|&nbsp; <b>简体中文</b>

> 协议版本: 1
> 传输: TCP, 控制端口 8080 + 升级端口 8081, little-endian
> 实现: `server/net/` (Asio 1.30.2, Standalone)
> 相关文档: [更新流程](update_flow_cn.md)

## 1. 传输模型

- TCP 流式协议. 默认控制端口 `8080`; 默认服务器升级端口 `8081`.
- 每帧由固定 40 字节帧头和恰好 `payload_bytes` 字节 payload 组成.
- 控制端口 (`8080`): 客户端发送 `CONTROL_REQUEST` 帧和可选的 `MODEL_DATA` 帧; 服务端发送 `CONTROL_RESPONSE` 帧并主动推送 `BF_DATA`, `SCAN_DATA` 和 `INFERENCE_DATA` 帧.
- 同时只维护一个控制客户端; 新连接替换旧连接.
- 控制响应优先于排队的数据帧发送; 单一写者串行输出, 帧不会穿插.
- 升级端口 (`8081`): 客户端通过 `UPDATE_*` 帧向服务端上传发布包. 它与控制连接分离, 使用相同的 40 字节帧头.
- 所有多字节整数字段均为 little-endian; JSON payload 为 UTF-8.

## 2. 帧格式

每帧以以下 40 字节帧头开始:

| 偏移 | 大小 | 字段 | 说明 |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `magic` | 字节 `"BEAM"` |
| 4 | 2 | `version` | 协议版本, `1` |
| 6 | 2 | `type` | 消息类型 (第 3 节) |
| 8 | 4 | `flags` | 保留; 发送方填 `0` |
| 12 | 4 | `payload_bytes` | payload 字节长度 |
| 16 | 4 | `request_id` | 配对控制请求与响应; 数据帧为 `0` |
| 20 | 4 | `reserved` | 保留; 发送方填 `0` |
| 24 | 8 | `sequence` | 分类型帧序号; 控制帧为 `0`; `UPDATE_CHUNK` 中为文件字节偏移 |
| 32 | 8 | `timestamp_ns` | 服务端发送时间 (UTC Unix 纳秒); 客户端请求填 `0` |

解码规则:

- 双方都先读取完整 40 字节帧头, 再精确读取 `payload_bytes` 字节 payload; 不搜索尾标记或分隔符.
- `magic` 必须为 `"BEAM"`, `version` 必须为 `1`, 否则帧非法.
- `type` 必须是第 3 节列出的值; 未知类型非法.
- 协议层最大 payload 为 8 MiB (`8388608` 字节). 控制端口还受 `configs/server_config.json` 中 `max-payload-bytes` 限制 (默认 `8388608`).
- `CONTROL_RESPONSE` 的 `request_id` 与对应 `CONTROL_REQUEST` 一致. 服务端推送数据帧时 `request_id` 为 `0`.
- `BF_DATA`, `SCAN_DATA`, `INFERENCE_DATA` 的 `sequence` 各自从 `1` 开始按流独立递增; 客户端通过序号缺口检测丢帧.

## 3. 消息类型

| 值 | 类型 | 端口 | 方向 | payload | 参考 |
| ---: | :--- | :--- | :--- | :--- | :--- |
| `0x0001` | `CONTROL_REQUEST` | `8080` | 客户端 → 服务端 | JSON 控制请求 | 第 4 节 |
| `0x0002` | `CONTROL_RESPONSE` | `8080` | 服务端 → 客户端 | JSON 控制响应 | 第 4 节 |
| `0x0003` | `BF_DATA` | `8080` | 服务端 → 客户端 | 32 字节数据头 + 采样 | 第 5 节 |
| `0x0004` | `SCAN_DATA` | `8080` | 服务端 → 客户端 | 32 字节数据头 + 扫描值 | 第 6 节 |
| `0x0005` | `INFERENCE_DATA` | `8080` | 服务端 → 客户端 | 32 字节数据头 + Q31 tensor | 第 7 节 |
| `0x0006` | `MODEL_DATA` | `8080` | 客户端 → 服务端 | 原始模型文件分块 | 第 12 节 |
| `0x0010` | `UPDATE_HELLO` | `8081` | 客户端 → 服务端 | JSON 上传请求 | 第 11 节 |
| `0x0011` | `UPDATE_READY` | `8081` | 服务端 → 客户端 | JSON 上传响应 | 第 11 节 |
| `0x0012` | `UPDATE_CHUNK` | `8081` | 客户端 → 服务端 | 二进制包分块; `sequence` = 文件偏移 | 第 11 节 |
| `0x0013` | `UPDATE_ACK` | `8081` | 服务端 → 客户端 | JSON 分块确认 | 第 11 节 |
| `0x0014` | `UPDATE_FINISH` | `8081` | 客户端 → 服务端 | JSON `{}` | 第 11 节 |
| `0x0015` | `UPDATE_RESULT` | `8081` | 服务端 → 客户端 | JSON 上传结果 | 第 11 节 |

方向与端口规则:

- 控制端口只接受客户端发来的 `CONTROL_REQUEST` 和 `MODEL_DATA`.
- 升级端口先接受 `UPDATE_HELLO`, 之后接受 `UPDATE_CHUNK` 和 `UPDATE_FINISH`.
- `MODEL_DATA` 只在控制端口接受; `UPDATE_*` 消息只在升级端口使用.

## 4. 控制协议

### 4.1 请求与响应信封

请求 (`CONTROL_REQUEST`):

```json
{"cmd":"start","params":{}}
```

| 字段 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `cmd` | string | 是 | 命令名 |
| `params` | object | 否 | 命令参数; 省略时默认为 `{}` |

响应 (`CONTROL_RESPONSE`):

```json
{"ok":true,"cmd":"start","error":0,"info":"","params":{}}
```

| 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `ok` | boolean | `error` 为 `0` 时为 `true`, 否则为 `false` |
| `cmd` | string | 请求中的命令名; 请求信封格式错误时为 `"invalid"` |
| `error` | integer | 控制错误码 (第 4.3 节) |
| `info` | string | 可读的结果或错误信息; 成功时通常为空 |
| `params` | object | 命令相关的返回对象; 无返回字段时为 `{}` |

信封规则:

- 请求 payload 必须是包含字符串 `cmd` 的 JSON 对象. JSON 非法, payload 非对象, 或 `cmd` 缺失/非字符串时返回错误 `1` 且 `"cmd":"invalid"`.
- 如果请求提供了 `params` 但不是 JSON 对象, 服务端返回错误 `3`, 响应中的 `cmd` 保持原命令名.
- 服务端把帧头中的 `request_id` 复制到响应帧头, 并将响应 `sequence` 设为 `0`.
- 控制命令在专用控制 worker 线程上串行执行; `ping` 是例外, 直接在网络线程回复.
- 控制响应通过优先队列发送, 先于排队的数据帧.

### 4.2 JSON 取值约定

- 数值参数和数值结果字段使用十进制 JSON 字符串, 例如 `{"fs":"50000.0"}` 和 `{"length":"256"}`.
- 布尔类标志使用字符串 `"0"` 和 `"1"`, 例如 `running`, `scan_enabled`, `inference_ready`.
- `array_config` 和 `fir_config` 是嵌套 JSON 对象, 其叶子数值遵循对应配置文件格式.
- 对于 `size` (`model_update_begin`, `UPDATE_HELLO`) 和 `length` (`set_fir_config`), 服务端也接受无符号 JSON 整数; 所有数值字段的规范写法仍为字符串.
- `change_beamformer` 的 `channel` 接受 ADC 通道名 (`A1`-`A8`, `B1`-`B8`) 或 0 起始索引 (`0`-`15`, 字符串或 JSON 整数).
- 命令参数表中未提及的字段会被忽略; 请求中省略的可选字段保持当前配置值.

### 4.3 错误码

| 错误码 | 名称 | 含义 |
| ---: | :--- | :--- |
| `0` | `OK` | 成功 |
| `1` | `INVALID_JSON` | 请求 JSON 非法, `cmd` 缺失/非法, 或请求 payload 无法读取 |
| `2` | `UNKNOWN_COMMAND` | `cmd` 不是支持的命令 |
| `3` | `INVALID_PARAMS` | 参数缺失/非法, 或配置校验失败 |
| `4` | `NOT_READY` | 设备/算法/配置/模型路径/升级管理器未就绪, 或启动/切换/应用失败 |
| `5` | `BUSY` | 控制 worker 队列满, 模型上传已在进行, 或操作冲突 |
| `6` | `INTERNAL` | 内部错误, 如硬件停止/重定向失败, 文件 I/O 错误, 或配置文件非法 |
| `7` | `UNAUTHORIZED` | 升级 token 缺失或错误 |
| `8` | `UPDATING` | 服务器升级进行中, 或 `applying` 状态下调用 `update_cancel` |

### 4.4 认证与升级状态规则

升级 token:

- `configs/server_config.json` 包含 `update-token` 和 `update-port`.
- 需要 `params.token` 的命令: `update_prepare`, `update_cancel`, `model_update_begin`, `model_update_end`, `model_update_abort`.
- token 缺失或不匹配返回错误 `7`.
- `update-token` 为空时, 不启动 `8081` 升级监听端口, 且所有 token 校验失败.

服务器升级进行中:

- 升级状态为 `idle`, `prepared`, `receiving`, `verifying`, `applying`, `success`, `failed`, `rolled_back` 之一.
- 状态为 `prepared`, `receiving`, `verifying` 或 `applying` 时, 控制端口只接受 `ack`, `get_status`, `update_status`, `update_cancel` 和 `get_array_config`; 其他命令返回错误 `8`.
- `ping` 在命令分发之前由网络线程直接处理, 升级进行中仍可用.
- 模型上传进行中时 `update_prepare` 返回错误 `5`; 服务器升级进行中时模型更新命令返回错误 `8`.
- 除 `applying` 外, 升级活动状态允许 `update_cancel`; `applying` 阶段调用返回错误 `8`.

### 4.5 命令总览

| 命令 | params | 说明 |
| :--- | :--- | :--- |
| `ack` | `{}` | 协议/服务器版本, 能力, 推理元数据, 限制 |
| `ping` | `{}` | 心跳; 返回 `server_time_ns` |
| `start` | `{}` | 按当前配置启动波束形成器 |
| `stop` | `{}` | 停止波束形成器并复位硬件 |
| `reset` | `{}` | 停止后按当前配置重启 |
| `change_beamformer` | `{"beamformer":"mvdr"}` | 切换算法: `mvdr`, `cbf`, `dcrcb`, `no_bf`; `no_bf` 可带 `channel` 选择直通通道 |
| `change_scan_taper` | `{"taper":"chebyshev","sidelobe_level_db":"30"}` | 选择 CBF 扫描幅度加权: `none`, `chebyshev` |
| `redirect` | `{"alt":"44.32","az":"-121.34"}` | 修改指向 |
| `validate_config` | 部分算法参数 | 校验候选算法参数但不应用 |
| `change_algorithm_parameters` | 部分算法参数 | 校验并应用新参数后重启 |
| `read_algorithm_parameters` | `{}` | 读取当前算法参数 |
| `enable_scan` | `{"points":"70","alt_min":"15.0","algorithm":"mvdr_dl"}` | 配置并开启扫描帧推送 |
| `disable_scan` | `{}` | 关闭扫描帧推送 |
| `get_status` | `{}` | 运行/扫描/推理/升级状态 |
| `get_array_config` | `{}` | 返回已保存的 `array_config.json` (`params.array_config`) |
| `set_array_config` | `{"array_config":{...}}` | 校验并持久化 `configs/array_config.json` |
| `set_fir_config` | `{"length":"128"}` | 校验并持久化 `configs/fir_config.json` 中的 FIR 长度 |
| `update_prepare` | `{"token":"..."}` | 停止信号处理并准备服务器升级 |
| `update_cancel` | `{"token":"..."}` | 取消待执行的服务器升级 |
| `update_status` | `{}` | 返回服务器升级状态和元数据 |
| `model_update_begin` | `{"token":"...","size":"...","sha256":"..."}` | 开始模型文件上传 |
| `model_update_end` | `{"token":"..."}` | 校验并替换模型文件 |
| `model_update_abort` | `{"token":"..."}` | 取消模型上传并删除临时文件 |

### 4.6 命令参考

每个命令的响应都使用第 4.1 节的信封. 下表列出各命令请求和响应的 `params` 专用字段. 除特别说明外, 所有数值字段均为十进制字符串.

#### 4.6.1 会话与能力命令

##### `ping`

| 项目 | 说明 |
| :--- | :--- |
| 请求 `params` | 无 (`{}`) |
| 响应 `params` | `server_time_ns` (string): 服务端 UTC Unix 时间, 单位纳秒 |
| 错误 | 无 |

响应示例:

```json
{"ok":true,"cmd":"ping","error":0,"info":"","params":{"server_time_ns":"1765180800123456789"}}
```

`ping` 在网络线程立即回复, 不会排在 `start`/`stop` 等控制命令之后. 客户端应周期性发送 (例如每 2 秒一次), 连续多次未收到或延迟过大时重连. 服务端不主动发送心跳.

##### `ack`

请求 `params`: 无 (`{}`).

响应 `params`:

| 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `protocol_version` | string | `"1"` |
| `server_version` | string | `./version.json` 中的 `version`; 缺失或非法时为 `"unknown"` |
| `capabilities` | object | `{"bf":"1","scan":"1","inference":"0" / "1"}` |
| `inference_tensor_length` | string | 输出 tensor 元素个数; 推理不可用时为 `"0"` |
| `inference_format` | string | `"q31"` |
| `limits` | object | 见下方 `limits` 字段表 |

`limits` 字段:

| 字段 | 说明 |
| :--- | :--- |
| `min_fs` | 最小支持采样率 Hz (`10.0`) |
| `max_fs` | ADC 控制器支持的最大采样率 |
| `min_frequency` | 最小波束形成频带边界 Hz (`10.0`) |
| `max_frequency` | 最大波束形成频带边界 Hz (`max_fs / 2`) |
| `fft_points` | 循环缓冲/FFT 点数 (默认配置 `1024`) |
| `dma_buffer_points` | 根据 `fs` 动态计算的 DMA 缓冲采样点数 (目标约为 `DMA_TARGET_BLOCKS_PER_SECOND` 个数据块/秒, 可在 `core/config.h` 配置) |
| `dma_buffer_count` | 根据 `fs` 动态计算的 DMA 描述符环个数 (目标约为 `DMA_RING_CYCLE_TARGET_MS` 的环周期, 并受硬件 DDR 与 SG BRAM 容量上限约束, 可在 `core/config.h` 配置) |
| `fir_length` | 当前配置的 FIR 滤波器长度 |
| `fir_min_length` | `fir_config.json` 中的最小 FIR 长度 |
| `fir_max_length` | FPGA 上报的最大 FIR 长度 |
| `inference_frame_time_ms` | 推理帧时长 ms |
| `inference_enabled` | `"0"` 或 `"1"` |
| `max_scan_points` | `enable_scan` 接受的 `points` 上限 (`10000`) |
| `min_scan_alt_deg` | 最低扫描仰角 (度) (`1.0`) |
| `max_wave_velocity` | 最大声速 m/s (`100000.0`) |

错误: 正常情况下无.

##### `get_status`

请求 `params`: 无 (`{}`).

响应 `params`:

| 字段 | 说明 |
| :--- | :--- |
| `running` | 波束形成器运行中为 `"1"`, 否则 `"0"` |
| `beamformer` | 当前算法名: `mvdr`, `cbf`, `dcrcb` 或 `no_bf` |
| `no_bf_channel` | 当前选择的 `no_bf` 直通 ADC 通道名 (`A1`-`A8`, `B1`-`B8`), 初始为 `A1` |
| `no_bf_channel_index` | 当前选择的 `no_bf` 直通通道索引 (`0`-`15`), 初始为 `0` |
| `fs` | 当前配置的采样率 |
| `scan_points` | 当前配置的扫描网格 `points` |
| `scan_alt_min` | 当前配置的扫描最低仰角 (度) |
| `scan_algorithm` | `"mvdr_dl"` 或 `"cbf"` |
| `scan_taper` | CBF 扫描幅度加权类型: `"none"` 或 `"chebyshev"` |
| `scan_taper_sidelobe_level_db` | Chebyshev 扫描加权目标旁瓣衰减 (dB) |
| `scan_enabled` | 扫描推送开启时为 `"1"`, 否则 `"0"` |
| `inference_ready` | 推理可用时为 `"1"`, 否则 `"0"` |
| `inference_tensor_length` | 输出 tensor 元素个数; 不可用时 `"0"` |
| `inference_format` | `"q31"` |
| `data_client` | 有数据客户端会话连接时为 `"1"`, 否则 `"0"` |
| `protocol_version` | `"1"` |
| `server_version` | `./version.json` 中的 `version` |
| `update_state` | 当前升级状态 (第 11.5 节) |

错误: 正常情况下无.

#### 4.6.2 波束形成控制命令

`validate_config` 和 `change_algorithm_parameters` 使用的算法参数字段:

| 字段 | 约束 | 说明 |
| :--- | :--- | :--- |
| `fs` | 有限值, `10 <= fs <= max_fs` 且被 ADC 支持 | 采样率 Hz |
| `wave_velocity` | 有限值, `0 < wave_velocity <= 100000` | 声速 m/s |
| `lower_frequency` | 有限值, `10 <= lower_frequency < fs/2` | 频带下界 Hz |
| `upper_frequency` | 有限值, `10 <= upper_frequency < fs/2`, 且 `lower_frequency < upper_frequency` | 频带上界 Hz |
| `snapshot_window_size` | 有限值, `>= 1.0` | 协方差快照窗口大小 |
| `covariance_average_index` | 有限值, `0 <= index < 1` | 协方差频域平均系数 |

校验还会检查当前配置的 DMA 缓冲个数/点数以及队列深度是否满足硬件限制.

##### `start`

请求 `params`: 无 (`{}`).
响应 `params`: 无.

校验当前配置并启动 (或重启) 波束形成器. 错误: `3` 当前配置非法; `4` 启动失败.

##### `stop`

请求 `params`: 无 (`{}`).
响应 `params`: 无.

停止信号处理线程并复位硬件. 错误: `6` 停止失败.

##### `reset`

请求 `params`: 无 (`{}`).
响应 `params`: 无.

按当前配置停止并重启波束形成器. 错误: `4` 停止或重启失败.

##### `change_beamformer`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `beamformer` | string | 是 | `mvdr`, `cbf`, `dcrcb` 或 `no_bf`; `no_bf` 跳过权重求解, 由 FIR 直接输出所选 ADC 通道原始采样 |
| `channel` | string 或 integer | 否 | 仅 `no_bf` 有效: ADC 通道 id (`0`-`15`, `A1`=0, ..., `B8`=15) 或通道名 `A1`-`A8`/`B1`-`B8`; 省略时默认 `A1` (通道 0). 其他算法携带该字段返回错误 `3` |

响应 `params`: `no_bf` 时返回 `channel` (通道名) 和 `channel_index` (`"0"`-`"15"`); 其他算法为空对象 `{}`.

停止波束形成器, 绑定所选算法, 更新上报的 `beamformer` 名称和 `no_bf` 直通通道, 然后按当前配置重启. 切换算法时保留协方差矩阵. 错误: `3` 算法缺失或非法, `channel` 非法或用于非 `no_bf` 算法; `4` 停止/切换/启动失败.

##### `redirect`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `alt` | string | 是 | 目标仰角 (度), `[-90, 90]` |
| `az` | string | 是 | 目标方位角 (度), `[-180, 180]` |

响应 `params`: 无.

使用当前 `wave_velocity` 更新指向方向和硬件 predelay. 错误: `3` `alt`/`az` 非法; `6` 重定向失败.

##### `validate_config`

请求 `params`: 上面算法参数字段的可选子集; 省略字段使用当前值.

响应 `params`:

| 字段 | 说明 |
| :--- | :--- |
| `frequency_resolution_hz` | FFT 频点间隔 `fs / fft_points` |
| `band_bins` | `[lower_frequency, upper_frequency]` 覆盖的 FFT 频点数 |
| `inference_frame_samples` | 在 `fs` 下单个推理帧所需采样点数; 推理不可用时为 `"0"` |
| `dma_buffer_points` | 根据候选 `fs` 动态计算的 DMA 缓冲点数 |
| `fir_length` | 当前 FIR 滤波器长度 |
| `snapshot_time_seconds` | `snapshot_window_size * fft_points / fs` |
| `block_period_seconds` | `dma_buffer_points / fs` |
| `warnings` | 分号分隔的警告: 频带不足 16 个 bin, 或 DMA 缓冲短于一个推理帧 |

不会修改配置或重启波束形成器. 错误: `3` 参数或配置非法.

##### `change_algorithm_parameters`

请求 `params`: 上面算法参数字段的可选子集; 省略字段保持当前值.

响应 `params`: 无.

校验候选配置, 停止波束形成器, 应用并重启. 只有操作成功后才更新保存的配置. 错误: `3` 参数或配置非法; `4` 应用/重启失败.

##### `read_algorithm_parameters`

请求 `params`: 无 (`{}`).

响应 `params`:

| 字段 | 说明 |
| :--- | :--- |
| `fs` | 采样率 Hz |
| `wave_velocity` | 声速 m/s |
| `lower_frequency` | 频带下界 Hz |
| `upper_frequency` | 频带上界 Hz |
| `snapshot_window_size` | 协方差快照窗口大小 |
| `covariance_average_index` | 协方差频域平均系数 |

错误: 正常情况下无.

#### 4.6.3 扫描控制命令

##### `change_scan_taper`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `taper` | string | 是 | CBF 扫描模式的空间幅度加权: `none` (均匀) 或 `chebyshev` |
| `sidelobe_level_db` | string | 否 | Chebyshev 目标旁瓣衰减 (dB), 范围 `[10, 80]`; 省略时保持当前值 |

响应 `params`:

| 字段 | 说明 |
| :--- | :--- |
| `taper` | 当前加权类型 |
| `sidelobe_level_db` | 当前 Chebyshev 旁瓣衰减 (dB) |

设置 CBF 扫描幅度加权. `chebyshev` 使用 Dolph-Chebyshev 窗, 按阵元到阵列中心的归一化距离映射并归一化使权重和为 1. 不会重启波束形成器; 扫描运行中时, 新加权在下一帧扫描更新生效. MVDR-DL 扫描模式保持自适应, 不使用固定幅度加权. 默认: `chebyshev`, `30` dB. 错误: `3` 加权类型或旁瓣衰减非法; `6` 扫描选项设置失败.

##### `enable_scan`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `points` | string | 是 | 扫描网格半计数, 整数, `[1, 10000]` |
| `alt_min` | string | 是 | 最低仰角 (度), 范围 `[1.0, 90.0]` |
| `algorithm` | string | 否 | `"mvdr_dl"` (默认) 或 `"cbf"` |

响应 `params`: 无.

使用当前 `wave_velocity` 更新扫描网格和算法选项, 并开启 `SCAN_DATA` 推送. MVDR-DL 在求解失败时逐频点回退均匀 CBF. CBF 扫描模式使用 `change_scan_taper` 选择的扫描加权. 扫描帧推送速率限制为不超过 `SCAN_MAX_RATE_HZ` (60 Hz). 错误: `3` 参数非法; `6` 扫描选项设置失败.

##### `disable_scan`

请求 `params`: 无 (`{}`).
响应 `params`: 无.

关闭 `SCAN_DATA` 推送. 错误: 正常情况下无.

#### 4.6.4 持久化配置命令

##### `get_array_config`

请求 `params`: 无 (`{}`).

响应 `params`:

| 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `array_config` | object | `configs/array_config.json` 解析后的内容 |

服务器升级进行中仍允许调用. 错误: `4` 配置路径缺失或文件无法打开; `6` 配置文件 JSON 非法.

##### `set_array_config`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `array_config` | object | 是 | 完整阵列配置对象, 使用 `configs/array_config.json` schema |

响应 `params`:

| 字段 | 值 | 说明 |
| :--- | :--- | :--- |
| `effective` | `"next_start"` | 新几何在下次服务器启动时生效 |

服务端先写临时文件, 使用与启动时相同的 `BeamFormingArray` 规则校验阵列几何, 然后原子重命名为 `configs/array_config.json`. 不会重启正在运行的波束形成器. 错误: `3` `array_config` 对象或几何非法; `4` 配置路径缺失; `6` 文件写入/替换失败; `8` 服务器升级进行中.

##### `set_fir_config`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `length` | string 或 integer | 是* | 新的 FIR 滤波器长度; 必须为 2 的幂 |
| `fir_config` | object | 否 | 包含 `length` 的替代包装对象; 存在时使用 `fir_config.length` |

\* `length` 需要提供在顶层或 `fir_config` 内部.

响应 `params`:

| 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `length` | string | 被接受的 FIR 滤波器长度 |
| `effective` | string | `"next_start"` |

长度必须为 2 的幂且位于 `ack.params.limits` 返回的 `[fir_min_length, fir_max_length]` 内. 默认硬件和配置下合法值为 `16, 32, 64, 128, 256, 512`. 服务端只修改 `length`, 保留其他字段, 原子写入 `configs/fir_config.json`, 不重启波束形成器. 服务器启动加载 `fir_config.json` 时也执行同样的 2 的幂校验. 错误: `3` 长度缺失/非法, 非 2 的幂或超出范围; `4` 配置路径缺失或不可读; `6` 配置 JSON 非法或文件写入/替换失败; `8` 服务器升级进行中.

#### 4.6.5 升级与模型更新命令

##### `update_prepare`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `token` | string | 是 | `configs/server_config.json` 中的升级 token |
| `force` | string 或 boolean | 否 | `"1"`/`true` 跳过硬件配置一致性检查, 并在应用时替换 `configs/hardware/fpga_config.json`; 默认 false |

响应 `params`:

| 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `update_port` | string | 升级监听端口 (`update-port`) |
| `current_version` | string | 当前已安装服务器版本 |
| `max_chunk_bytes` | string | 建议分块大小 (`"1048576"`, 1 MiB) |

停止波束形成器和所有信号处理, 复位硬件, 清理之前的暂存文件, 并将升级状态设为 `prepared`. 之后需通过升级端口上传. 启用 `force` 时, 升级包校验只跳过已安装配置与包内 `configs/hardware/fpga_config.json` 的一致性检查; SHA-256, 压缩包安全, 版本信息, 架构和内核 vermagic 校验仍然执行, 并在应用阶段安装包内硬件配置. 错误: `3` force 参数非法; `4` 升级管理器不可用; `5` 模型上传进行中; `6` 波束形成器停止或状态写入失败; `7` token 错误; `8` 另一个服务器升级正在进行.

##### `update_cancel`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `token` | string | 是 | 升级 token |

响应 `params`:

| 字段 | 值 |
| :--- | :--- |
| `state` | `"idle"` |

取消待执行的升级, 关闭上传文件并删除暂存升级包文件. 如果调用 `update_prepare` 时波束形成器正在运行, 取消成功后会按当前配置重新启动它. 状态为 `applying` 时不允许 (错误 `8`). 错误: `4` 升级管理器不可用; `7` token 错误; `8` 正在应用升级或取消失败; `3`/`4`/`6` 表示取消成功但波束形成器重启失败.

##### `update_status`

请求 `params`: 无 (`{}`).

响应 `params`:

| 字段 | 说明 |
| :--- | :--- |
| `state` | `idle`, `prepared`, `receiving`, `verifying`, `applying`, `success`, `failed` 或 `rolled_back` |
| `from_version` | 升级状态中记录的源版本 |
| `to_version` | 本次升级记录的目标版本; 检测前可能为空 |
| `message` | 最近一次状态或错误信息 |
| `updated_at` | 最近状态变化的 UTC 时间 (`YYYY-MM-DDTHH:MM:SSZ`) |
| `current_version` | 当前运行的服务器版本 |

服务器升级进行中仍允许调用. 状态持久化在 `beamedge/update_state.json`. 错误: 正常情况下无.

##### `model_update_begin`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `token` | string | 是 | 升级 token |
| `size` | string 或 integer | 是 | 模型文件字节数, `1` 到 `268435456` (256 MiB) |
| `sha256` | string | 是 | 64 个十六进制字符 (大小写不敏感) |

响应 `params`:

| 字段 | 值 |
| :--- | :--- |
| `restart_required` | `"1"` |

在 `configs/rknn_config.json` 的 `rknn-model.path` 配置路径旁创建 `<model_path>.tmp`. 执行本命令后, 在同一连接上发送 `MODEL_DATA` 帧携带原始模型数据. 错误: `3` `size` 或 SHA-256 非法; `4` 模型路径未配置; `5` 模型上传已在进行; `6` 无法打开临时文件; `7` token 错误; `8` 服务器升级进行中.

##### `model_update_end`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `token` | string | 是 | 升级 token |

响应 `params`:

| 字段 | 类型 | 说明 |
| :--- | :--- | :--- |
| `model_path` | string | 配置的目标模型路径 |
| `restart_required` | string | `"1"` |

校验接收字节数等于 `size` 且 SHA-256 一致; 成功后原子重命名临时文件到模型路径. 任意失败都会删除临时文件. 新模型在服务器重启后生效. 错误: `3` 大小或 SHA-256 不匹配; `4` 没有活动的模型上传; `6` 重命名失败; `7` token 错误; `8` 服务器升级进行中.

##### `model_update_abort`

| 参数 | 类型 | 必填 | 说明 |
| :--- | :--- | :--- | :--- |
| `token` | string | 是 | 升级 token |

响应 `params`: 无.

关闭上传文件, 清理上传状态并删除临时文件. 没有活动上传时调用也返回成功. 错误: `7` token 错误; `8` 服务器升级进行中.

## 5. BF_DATA

payload 布局: 32 字节数据头, 后接 `sample_count` 个 little-endian 有符号 32 位 Q16.16 采样.

| 偏移 | 大小 | 字段 | 说明 |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `sample_rate_millihz` | 采样率 Hz × 1000 |
| 4 | 4 | `sample_count` | 采样点数 |
| 8 | 4 | `sample_format` | `1 = int32 Q16.16` |
| 12 | 20 | `reserved` | 保留, 0 |
| 32 | `sample_count * 4` | `samples` | little-endian 有符号 int32 Q16.16 采样 |

- `payload_bytes` 必须等于 `32 + sample_count * 4`.
- 采样换算: `value = int32(raw) / 65536.0`.
- 帧头 `sequence` 每个 BF 帧递增; 客户端通过序号缺口检测丢帧.
- 帧头 `request_id` 为 `0`; `timestamp_ns` 为帧创建时的服务端时间.
- 推理结果不在 BF 数据头中携带, 由 `INFERENCE_DATA` 单独发送.
- 波束形成器运行且存在控制客户端会话时推送.

## 6. SCAN_DATA

payload 布局: 32 字节数据头, 后接 `data_points` 个 little-endian 无符号 16 位归一化值.

| 偏移 | 大小 | 字段 | 说明 |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `points_half` | `enable_scan` 传入的扫描网格半计数 `points` |
| 4 | 4 | `data_points` | 本帧中的数值个数 |
| 8 | 4 | `sample_rate_millihz` | 采样率 Hz × 1000 |
| 12 | 4 | `alt_min_mdeg` | 有符号 int32, 最低仰角 度 × 1000 |
| 16 | 4 | `min_power_mdb` | 有符号 int32, 最小功率 dB × 1000 |
| 20 | 4 | `max_power_mdb` | 有符号 int32, 最大功率 dB × 1000 |
| 24 | 4 | `scan_format` | `1 = uint16 min-max normalized` |
| 28 | 4 | `reserved` | 保留, 0 |
| 32 | `data_points * 2` | `values` | little-endian uint16 值, 范围 `[0, 65535]` |

- `payload_bytes` 必须等于 `32 + data_points * 2`.
- 客户端使用 `points_half` 和 `alt_min_mdeg` 生成同一套斐波那契扫描网格, 并用 `data_points` 校验实际点数.
- 使用 `min_power_mdb` / `max_power_mdb` 还原 dB:

```text
power_dB = min_power_mdb / 1000
         + (raw / 65535.0) * (max_power_mdb - min_power_mdb) / 1000
```

- 帧头 `sequence` 每个扫描帧递增.
- 仅在 `enable_scan` 开启扫描且存在控制客户端会话时推送; `disable_scan` 后停止. 推送速率限制为不超过 `SCAN_MAX_RATE_HZ` (60 Hz).

## 7. INFERENCE_DATA

payload 布局: 32 字节数据头, 后接 `tensor_length` 个 little-endian 有符号 32 位 Q31 元素.

| 偏移 | 大小 | 字段 | 说明 |
| ---: | ---: | :--- | :--- |
| 0 | 4 | `tensor_length` | tensor 元素个数 |
| 4 | 4 | `data_format` | `1 = int32 Q31` |
| 8 | 24 | `reserved` | 保留, 0 |
| 32 | `tensor_length * 4` | `tensor` | little-endian int32 Q31 元素 |

- `payload_bytes` 必须等于 `32 + tensor_length * 4`.
- 每个元素按 `value = int32(raw) / 2^31` 解码.
- 转换前服务端先按 `max(abs(tensor))` 归一化输出 tensor; 归一化前幅值由模型输出决定.
- 每个推理帧的 `tensor_length` 等于 `ack` 和 `get_status` 返回的 `inference_tensor_length`.
- 帧头 `sequence` 每个推理帧递增.
- 推理可用, 波束形成器运行且存在控制客户端会话时推送. 推送速率限制为不超过 `INFERENCE_MAX_RATE_HZ` (10 Hz).

## 8. 发送与背压

- 单控制连接, 单一写者; 控制响应优先于排队数据帧, 每次完整写完一帧.
- 新控制客户端连接替换旧会话; 旧会话被关闭.
- 数据队列: `data-queue-frames` (默认 `64` 帧). 满时丢弃最旧帧; 客户端通过 `sequence` 缺口检测.
- 控制响应队列: `control-queue-frames` (默认 `16` 帧). 满时关闭连接.
- 控制 worker 队列: 默认 64 条命令. 满时立即返回错误 `5` (`control queue full`).
- 控制命令在控制 worker 线程中按提交顺序串行执行; `ping` 直接在网络线程回复.
- 控制端口入站 payload 受 `max-payload-bytes` 限制 (默认 `8388608`). 超过限制时关闭连接.
- 仅在存在客户端会话时产生出站数据帧; 无会话时波束形成器结果回调也会丢弃.
- `get_status` 返回运行状态, 当前算法, 扫描选项, 推理可用性, 会话存在状态以及升级状态.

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
server/update/sha256.h/.cpp        # 模型与升级校验 SHA-256
tools/update-tool/main.cpp         # C++ 升级辅助工具 (JSON/SHA-256/配置校验与状态写入)
scripts/runtime/update/apply_update.sh # 独立升级编排脚本, 调用 beamedge-update-tool
server/test/mock_control_service.h  # mock 控制服务
server/test/mock_server.cpp         # 无板卡 mock server
server/test/net_tests.cpp           # 帧编解码 + loopback 控制/数据测试
```

Asio: `3rdparty/asio`, Standalone Asio 1.30.2, Boost Software License.

## 10. 构建与联调

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target beamedge_mock_server beamedge_net_tests
ctest --test-dir build -R beamedge_net_tests --output-on-failure
./build/beamedge_mock_server --bind 127.0.0.1 --port 18080 --rate 2
```

mock server 支持核心控制命令和合成 BF/扫描数据, 不依赖 FPGA/RKNN, 可在 Windows/Linux 主机运行, 便于客户端联调.

## 11. 服务器升级协议 (端口 8081)

### 11.1 端口与连接准备

- 升级监听绑定 `0.0.0.0:<update-port>` (默认 `8081`, 由 `configs/server_config.json` 的 `update-port` 配置).
- 只有 `update-port > 0` 且 `update-token` 非空时才启动监听.
- 升级帧使用与第 2 节相同的 40 字节帧格式. 该端口入站帧最大 payload 为协议上限 `8388608` 字节.
- 同一时间只处理一个上传连接.
- 上传前客户端必须在控制端口 (`8080`) 调用 `update_prepare` 并携带静态 token. 该命令停止所有信号处理并将升级状态设为 `prepared`.

### 11.2 消息

| 值 | 消息 | 方向 | payload |
| ---: | :--- | :--- | :--- |
| `0x0010` | `UPDATE_HELLO` | 客户端 → 服务端 | JSON `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}` |
| `0x0011` | `UPDATE_READY` | 服务端 → 客户端 | JSON `{"ok":true,"resume_offset":"<n>","chunk_size":"<n>"}` 或 `{"ok":false,"error":"<code>","info":"..."}` |
| `0x0012` | `UPDATE_CHUNK` | 客户端 → 服务端 | 二进制分块; 帧 `sequence` 为包内绝对字节偏移 |
| `0x0013` | `UPDATE_ACK` | 服务端 → 客户端 | JSON `{"ok":true,"received":"<n>"}` 或 `{"ok":false,"error":"chunk_failed","info":"..."}` |
| `0x0014` | `UPDATE_FINISH` | 客户端 → 服务端 | JSON `{}` |
| `0x0015` | `UPDATE_RESULT` | 服务端 → 客户端 | JSON `{"ok":true,"state":"applying","info":"..."}` 或 `{"ok":false,"state":"failed","error":"<code>","info":"..."}` |

升级 JSON 消息中的数值字段为十进制字符串. 与控制响应不同, 升级消息中的错误字段 `error` 是符号字符串, 不是数字控制错误码. `UPDATE_READY` 和 `UPDATE_RESULT` 的 `request_id` 为 `0`; `UPDATE_ACK` 回显对应 `UPDATE_CHUNK` 帧的 `request_id`.

### 11.3 上传时序与错误响应

1. 连接升级端口, 第一帧发送 `UPDATE_HELLO`.
   - `token`: 必填静态 token.
   - `size`: 必填升级包字节数; `1 <= size <= 67108864` (64 MiB).
   - `sha256`: 必填 64 个十六进制字符; 输入大小写不敏感, 服务端统一转小写.
   - 成功响应: `UPDATE_READY`, `ok:true`, 包含 `resume_offset` 和 `chunk_size` (`"1048576"`, 建议分块 1 MiB). 帧 `request_id` 为 `0`.
   - 错误响应: `UPDATE_READY`, `ok:false`, 包含 `error` 和 `info`; `error` 为 `invalid_json`, `invalid_params` 或 `begin_upload_failed`.
2. 从 `resume_offset` 开始发送一个或多个 `UPDATE_CHUNK` 帧.
   - 帧 `sequence` 必须等于服务端已保存的总字节数.
   - payload 不能为空, 不能超过声明的包剩余大小, 也不能超过帧 payload 上限.
   - 每个有效分块, 服务端回复同 `request_id` 的 `UPDATE_ACK`, `ok:true`, `received` 为新的累计接收字节数.
   - 出错时服务端回复 `UPDATE_ACK`, `ok:false`, `error:"chunk_failed"`, `info` 为详情, 然后关闭连接. `info` 可能为 `unexpected chunk offset`, `chunk exceeds package size`, `empty chunk`, `no active upload` 等.
3. 连接中断后的续传:
   - 重新连接升级端口并发送相同的 `UPDATE_HELLO` (`token`, `size`, `sha256`).
   - 当当前状态为 `receiving`, 暂存元数据中的 `sha256` 和 `size` 与请求一致, 且暂存文件大小不超过 `size` 时, `UPDATE_READY.resume_offset` 返回已保存字节数, 从该偏移继续上传.
   - 否则清空暂存并从 `resume_offset = 0` 开始.
4. 发送 `UPDATE_FINISH`, payload 为 `{}`. 上传会话使用 `UPDATE_HELLO` 中的 token; `UPDATE_FINISH` 的 payload 除此之外被忽略.
   - 失败响应: `UPDATE_RESULT`, `ok:false`, `state:"failed"`, `error:"verify_failed"`, `info` 为详情. 包括接收大小不一致和校验失败.
   - 成功响应: `UPDATE_RESULT`, `ok:true`, `state:"applying"`, `info` 为校验输出. 随后服务端关闭升级连接并启动升级脚本.
5. 非预期帧处理:
   - 第一帧不是 `UPDATE_HELLO` 时, 服务端发送 `UPDATE_RESULT` (`ok:false`, `state:"failed"`, `error:"unexpected_frame"`, `info:"expected UPDATE_HELLO"`) 并关闭连接.
   - 合法 `UPDATE_HELLO` 之后收到 `UPDATE_CHUNK` 和 `UPDATE_FINISH` 以外的帧时, 服务端发送 `UPDATE_RESULT` (`ok:false`, `state:"failed"`, `error:"unexpected_frame"`, `info:"expected UPDATE_CHUNK or UPDATE_FINISH"`) 并关闭连接.

板端暂存文件:

- `beamedge/.update/package.tar.gz`: 接收到的升级包.
- `beamedge/.update/package.meta`: 暂存的 `sha256 size`.
- `beamedge/update_state.json`: 持久化升级状态.

### 11.4 校验与安装

收到 `UPDATE_FINISH` 后服务器进入 `verifying` 并执行:

```bash
bash ./scripts/update/apply_update.sh --verify \
  --package .update/package.tar.gz --sha256 <sha256>
```

校验内容:

- 已接收 tar 包的 SHA-256 与 `UPDATE_HELLO` 中的 `sha256` 一致.
- 压缩包所有条目都在 `beamedge/` 下, 不含 `..` 路径逃逸, 且包含 `beamedge/server`, `beamedge/version.json`, `beamedge/scripts/update/apply_update.sh`, `beamedge/scripts/update/beamedge-update-tool`, `beamedge/scripts/runtime/run_server.sh`, `beamedge/scripts/setup/beamedge-server.service.template`, `beamedge/xdma.ko`, 以及 `beamedge/fftw3/` 和 `beamedge/rknpu2/` 下的文件.
- `beamedge/version.json` 是合法 JSON, 包含可解析的 `version`, `arch` 为 `aarch64`, 以及 `kernel_vermagic`.
- 已安装版本信息存在时, `kernel_vermagic` 与已安装值一致 (优先取已安装 `version.json`, 缺失时从已安装 `xdma.ko` 提取).
- 只比较 `configs/hardware/fpga_config.json`: 板端文件和包内文件都按 JSON 解析后比较键值语义, 忽略空白, 换行, 缩进格式和对象 key 顺序. 这是唯一与硬件绑定的配置; 其他配置文件不校验, 也不会被替换. `fpga_config.json` 缺失, 非法或不一致会同时拒绝升级和降级; 如果 `update_prepare` 带 `force`, 则跳过该一致性比较, 包内配置仍会校验为合法 JSON 并在应用阶段安装.

校验通过后服务端后台启动独立升级脚本 (`beamedge/scripts/update/apply_update.sh --apply`), 返回 `UPDATE_RESULT {"ok":true,"state":"applying",...}`, 并关闭升级连接. 服务器由 systemd 管理时, 升级脚本作为独立临时 systemd 单元启动, 避免停止 `beamedge-server.service` 时被一起终止; 手动启动时使用 `setsid` 或 `nohup`. 升级脚本:

- 再次校验升级包并持有 `.update/lock`.
- 如果 `beamedge-server.service` 处于活动状态则使用 systemd 模式; 否则使用手动模式, 通过 `/run/beamedge.pid` 或匹配的 `server --server-config` 进程启停, 并通过 `scripts/runtime/run_server.sh` 重启.
- 备份当前 `beamedge/server`, `beamedge/version.json`, updater 文件 `scripts/update/apply_update.sh` 和 `scripts/update/beamedge-update-tool`, `scripts/runtime/run_server.sh`, `xdma.ko`, `fftw3/` 和 `rknpu2/` (force 模式还包括 `configs/hardware/fpga_config.json`); systemd 模式下如果服务单元模板渲染结果与 `/etc/systemd/system/beamedge-server.service` 不同, 同时备份当前服务单元. 停止服务器, 原子替换文件和目录; 服务单元需要刷新时原子替换服务单元并执行 `systemctl daemon-reload` (内容相同则跳过, 不执行 `systemctl enable/disable`, 不修改 drop-in), 然后启动服务器并最多等待 20 秒进行健康检查 (服务/PID 存活且控制端口可建立 TCP 连接).
- force 模式下如果未枚举到 Xilinx PCIe 设备, 启动服务器前尝试 `/sys/bus/pci/rescan`; 如果 PCIe 仍无法枚举或健康检查失败, 记录强制更新已完成, 并在 `beamedge-server.service` 已启用时重启系统, 重启后由 systemd 启动新服务器.
- 普通模式下替换或健康检查失败时恢复备份文件和服务单元 (重新 `daemon-reload`) 并重启旧版本.
- 将最终状态写入 `beamedge/update_state.json`.

完整升级/降级流程与回滚细节见 [更新流程](update_flow_cn.md).

### 11.5 升级状态与状态机

`update_status` 返回第 4.6.5 节列出的状态字段. 状态值如下:

| 状态 | 含义 |
| :--- | :--- |
| `idle` | 无升级进行中 |
| `prepared` | 信号处理已停止, 等待在 `8081` 端口上传 |
| `receiving` | 正在接收或续传升级包分块 |
| `verifying` | 正在执行 SHA-256, 压缩包, 版本和硬件配置校验 |
| `applying` | 升级脚本已启动, 正在停止/替换/重启服务器 |
| `success` | 新服务器启动并通过健康检查 |
| `failed` | 准备, 上传或校验失败 |
| `rolled_back` | 新服务器健康检查失败或替换失败, 已恢复旧版本 |

状态文件记录 `state`, `from_version`, `to_version`, `message` 和 `updated_at`, 并跨服务器重启保留.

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

| 字段 | 说明 |
| :--- | :--- |
| `name` | 包名, `beamedge-server` |
| `version` | `ack` 和 `get_status` 返回的发布版本 |
| `arch` | 目标架构, 必须为 `aarch64` |
| `protocol_version` | 网络协议版本, `1` |
| `kernel_vermagic` | 包内 `xdma.ko` 的内核 vermagic |

`version` 是发布版本字符串, 通过 `ack.server_version` 和 `get_status.server_version` 上报. 升级和降级兼容性由 `arch`, `kernel_vermagic` 和 `configs/hardware/fpga_config.json` 决定.

### 11.7 认证与完整性

- 认证使用 `configs/server_config.json` 中的静态 token `update-token`. 发布包默认 token 为 `beamedge-update`, 部署前请在板端和客户端修改.
- token 为空时禁用升级监听端口和升级命令.
- 完整性只使用 SHA-256, 不加密也不使用包签名; 客户端传入来自发布包 `SHA256SUMS.txt` 的期望 SHA-256.
- 升级包大小上限 64 MiB; 建议上传分块大小 1 MiB.

## 12. 模型更新 (端口 8080)

模型更新通过控制端口上的控制命令和二进制 `MODEL_DATA` 帧完成, 独立于服务器升级. 所有模型命令都要求 `params.token`; 服务器升级进行中返回错误 `8`.

### 12.1 流程

1. 发送 `model_update_begin`, 参数
   `{"token":"...","size":"<bytes>","sha256":"<64 hex>"}`.
   - `size` 必须为 `1..268435456` 字节 (256 MiB).
   - `sha256` 为 64 个十六进制字符 (大小写不敏感).
   - 服务端在 `configs/rknn_config.json` 的 `rknn-model.path` 配置路径旁创建 `<model_path>.tmp`, 并截断已有临时文件.
   - 响应 `params`: `{"restart_required":"1"}`.
2. 发送一个或多个 `MODEL_DATA` 帧 (`0x0006`), payload 为原始文件分块.
   - 使用同一连接.
   - 总字节数必须等于 `size`; 每帧 payload 同时受控制端口 `max-payload-bytes` 限制.
   - `MODEL_DATA` 帧不产生控制响应. 无活动上传时发送数据, 超出声明大小或写入失败时, 服务端关闭连接.
   - `model_update_begin`/`end`/`abort` 是控制命令, 必要时可在同一连接的分块之间发送.
3. 发送 `model_update_end`, 参数 `{"token":"..."}`.
   - 服务端校验接收字节数等于 `size` 且 SHA-256 一致.
   - 成功后原子重命名临时文件到模型路径, 返回
     `{"model_path":"...","restart_required":"1"}`.
   - 不匹配或失败时删除临时文件, 返回错误 `3` (大小/SHA 不匹配) 或 `6` (重命名失败).
4. `model_update_abort`, 参数 `{"token":"..."}`: 关闭上传, 删除临时文件, 返回 `ok:true` 和空 `params`.

### 12.2 `MODEL_DATA` 帧

| 字段 | 值 |
| :--- | :--- |
| 帧类型 | `0x0006` |
| 端口 | 控制端口 (`8080`) |
| 方向 | 客户端 → 服务端 |
| payload | 原始模型文件字节 |
| `request_id` / `sequence` | 模型数据不使用; 填 `0` |

新模型在服务器重启后生效 (`restart_required` 为 `"1"`).

## 13. 阵列与 FIR 配置命令

`configs/array_config.json` 和 `configs/fir_config.json` 持久化在板端, 不参与升级兼容性校验 (升级只校验 `configs/hardware/fpga_config.json`). 修改会原子写入文件, 并在下次服务器启动时生效.

### 13.1 阵列配置

- `get_array_config` 在 `params.array_config` 中返回当前保存的文件内容 (schema 与 `configs/array_config.json` 相同). 服务器升级进行中仍允许调用.
- `set_array_config` 接收 `params.array_config` 完整 JSON 对象, 使用与启动时相同的 `BeamFormingArray` 规则校验阵列几何, 并原子写入 `configs/array_config.json`. 不会重启正在运行的波束形成器; 结果包含 `"effective":"next_start"`. `beam_forming_array` schema 见 `configs/array_config.json`.

### 13.2 FIR 配置

- `configs/fir_config.json` 包含 `length`, `minimum-length` 和 `description`; 只有 `length` 可配置.
- 最大长度由硬件提供, 并通过 `ack.params.limits.fir_max_length` 上报; 最小长度通过 `fir_min_length` 上报. `set_fir_config` 接收 `{"length":"<n>"}` (或 `{"fir_config":{"length":"<n>"}}`).
- `length` 必须是 2 的幂且位于 `[fir_min_length, fir_max_length]` 内; 默认硬件下合法值为 `16, 32, 64, 128, 256, 512`. 服务器启动加载 `fir_config.json` 时执行同样的校验.
- 成功后服务端只修改 `length`, 保留其他字段, 原子写入 `configs/fir_config.json`, 不重启波束形成器, 返回 `length` 和 `"effective":"next_start"`.
- 非法值返回错误 `3`.

---

_Shixuan Liu 2025_
