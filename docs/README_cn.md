# <img src="./logo_silver.svg" alt="BeamEdge logo" width="24" height="24" /> BeamEdge 板端服务器

**声学波束形成与识别一体化平台 · 板端服务器**

<img src="https://img.shields.io/badge/C%2B%2B-17-00599C.svg?style=flat-square" alt="C++17" /> <img src="https://img.shields.io/badge/CMake-%E2%89%A5%203.10-064F8C.svg?style=flat-square" alt="CMake >= 3.10" /> <img src="https://img.shields.io/badge/platform-Linux%20%7C%20ARM64-lightgrey.svg?style=flat-square" alt="Platform" />

<a href="../README.md">English</a> &nbsp;|&nbsp; <b>简体中文</b>

BeamEdge 板端服务器是 BeamEdge 声学波束形成与识别一体化平台的服务器端, 面向声学故障定位与识别应用, 运行于 **RK3568 (ARM64)** 平台, 通过 **XDMA** 与板载 **XC7A100T (Artix-7) FPGA** 交互:

- **FPGA 数据通路** - 采集, 预延迟, FIR 滤波与 DMA.
- **RK3568 处理** - 空间协方差估计, 波束形成权重与 FIR 系数计算, 以及 **RKNN NPU** 故障推理.
- **网络服务** - 单端口 TCP 提供控制消息与波束形成, 扫描, 推理数据.

<div align="center">
  <img src="server_structure.png" alt="BeamEdge 板端服务器架构" width="700" />
</div>

相关仓库: [beamedge](https://github.com/ShixuanLiu9527/beamedge.git)

## 主要特性

- **FPGA 数据采集** - 基于 XDMA 的 AXI-Lite 寄存器访问与 AXI-Stream/DDR 数据传输.
- **宽带波束形成**
  - 支持 `CBF`, `MVDR`, `DCRCB` 三种可插拔算法和 `no_bf` 直通模式, 由常驻的 `BeamFormingEngine` 统一管理; `no_bf` 跳过权重求解, 由 FIR 直接输出可选 ADC 通道的原始采样 (默认 `A1`/通道 0);
  - 引擎持有阵列, 信号历史, 协方差矩阵, 扫描状态和 FIR 滤波器组;
  - 切换算法时保留协方差矩阵, 新算法从已收敛的估计开始, 无需重新累积快照;
  - 阵列几何从 JSON 加载, 并归一化为 ADC 通道顺序(`A1`-`A8`, `B1`-`B8`).
- **FIR 滤波器组** - 根据波束形成权重生成期望频率响应, 经 FFTW3 转换为 FIR 系数并下发 FPGA.
- **扫描模式** - 限速的协方差快照, CBF 功率图计算与归一化扫描帧发布.
- **故障检测与识别** - 特征提取, RKNN NPU 推理与后处理.
- **网络服务** - 单 TCP 端口, JSON 控制消息与二进制数据流(波束形成结果, 扫描图, 推理 tensor); 有界队列与丢弃策略保护实时路径.
- **调试工具** - `fpga_tool` 寄存器/内存访问工具, 以及可在主机上独立构建的 mock server 和网络测试.

## 架构

| 层次 | 职责 |
| :--- | :--- |
| FPGA (`XC7A100T`) | ADC 采集, 预延迟, FIR 滤波器组, DMA 缓冲 |
| XDMA 驱动 | PCIe 枚举, AXI-Lite/Stream 访问, 中断投递 |
| BeamEdge 板端服务器 (`RK3568`) | 信号处理, 波束形成, 推理, TCP 服务 |
| 网络客户端 | 控制命令与二进制遥测消费者 |

处理流程:

1. **采集** - 环形缓冲线程从 FPGA 读取定长多通道帧, 并转换为 `SignalData`(16 个 ADC 通道).
2. **波束形成** - `BeamFormingEngine` 输入信号, 更新空间协方差矩阵, 计算各频点权重并生成 FIR 滤波器组.
3. **硬件回写** - 将预延迟值与 FIR 系数写回 FPGA.
4. **推理** - 波束形成结果帧送入特征提取器与 RKNN 模型; tensor 在就绪后限速发布.
5. **扫描** - 开启后, 协方差快照转换为归一化功率图并限速推送.
6. **网络** - 控制请求与二进制数据帧在单一 TCP 会话中复用.

## 目录结构

```text
.
├── 3rdparty/     # 内置依赖: Asio, Eigen, FFTW3, nlohmann/json, RKNN Runtime, spdlog
├── core/         # beamedge_core 静态库
│   ├── algo/
│   │   ├── bf/       # 波束形成引擎, 阵列模型, CBF/MVDR/DCRCB 算法, FIR 滤波器组
│   │   ├── detector/ # 故障检测调度
│   │   ├── dsp/      # FFTW3 封装与信号处理工具
│   │   ├── inference/# 特征提取, RKNN 启动器, 后处理
│   │   └── utils/    # 数学工具(迭代求解, 矩阵分解, 扫描网格等)
│   ├── fpga/     # XDMA 设备抽象与数据转换
│   ├── hybrid/   # FPGA + ARM 混合波束形成调度
│   ├── logger/   # 日志与运行时检查
│   ├── misc/     # 对齐缓冲, 线程池, 文件/字符串工具, 限速器
│   └── config.h  # 编译期全局配置
├── cmake/        # 交叉编译工具链
├── configs/      # JSON 配置模板
├── docs/         # 构建指南, 协议, FPGA 工具及中文 README
├── pcie/         # XDMA 内核驱动源码
├── scripts/      # 构建/准备/发布脚本
│   ├── build/    # 编译脚本
│   ├── prepare/  # 运行目录准备脚本
│   └── runtime/  # 板端配置与启动脚本
├── server/       # beamedge_net + 服务器应用
│   ├── net/      # Standalone Asio 网络层
│   └── test/     # Mock server 与网络测试
├── tools/
│   ├── bf-sim/   # Python 波束形成仿真
│   └── fpga-cli/ # FPGA 调试工具
├── build.sh      # 驱动 + 服务器 + 工具构建脚本
├── CMakeLists.txt
└── main.cpp      # 服务器入口
```

## 环境依赖

- **目标平台**: RK3568 (ARM64) Linux, 具备 XDMA 驱动所需的内核源码与构建环境.
- **开发机**: Linux x86_64, CMake **>= 3.10**, 支持 C++17 的 aarch64 交叉工具链.
- **依赖库**: Asio, Eigen, FFTW3, nlohmann/json, RKNN Runtime, spdlog 已内置于 `3rdparty/`, 无需系统安装.
- **硬件**: 运行 BeamEdge 比特流的 XC7A100T FPGA, 支持 XDMA 的 PCIe 链路, 以及客户端网络接口.

## 构建与发布

> [!NOTE]
> 本地构建仅用于开发调试. 正式版本或板端部署请使用官方 Release 包.

官方 Release 由 `v*` tag 自动构建并发布在
[GitHub Releases](https://github.com/ShixuanLiu9527/beamedge-server/releases).
本地构建会针对目标内核编译 XDMA 模块; 发布包使用预编译的
`.github/prebuilt/xdma.ko`, userspace 部分复用同一套构建脚本.
Pre-checkin 按需触发: 在 PR 评论 `precheckin` 或运行 `./precheckin.sh`; 默认
只构建, 加 `--package` 才生成发布包. 最新提交必须通过 `Pre-checkin` 检查后才能
合入.

### 本地构建

1. 在 [`cmake/rk3568_toolchain.cmake`](../cmake/rk3568_toolchain.cmake) 中设置交叉编译器路径.
2. 在 [`build.sh`](../build.sh) 中设置 `XDMA_ARCH`, `XDMA_CROSS_COMPILE`, `XDMA_KERNEL_DIR`.
3. 编译:

```bash
sudo bash ./build.sh --all       # XDMA 驱动 + 服务器 + FPGA 工具
sudo bash ./build.sh --xdma      # 仅 XDMA 驱动
sudo bash ./build.sh --server    # 仅服务器 + FPGA 工具
```

其他命令: `--clean-all`, `--clean-xdma`, `--clean-server`, `--help`.

构建产物位于 `build/`(`server`, `tools/fpga-cli/fpga_tool`, `xdma/xdma.ko`, `3rdparty/fftw3/`, `scripts/`) 和 `<repo>/beamedge/`. 完整流程见 [构建与使用](build_and_usage_cn.md).

### 发布包

推送 `v*` tag 会启动 [`.github/workflows/server-release.yml`](../.github/workflows/server-release.yml), 完成 tag 与发布说明检查, 交叉编译服务器, 使用预编译 XDMA 模块生成 `beamedge/`, 并在 [GitHub Releases 页面](https://github.com/ShixuanLiu9527/beamedge-server/releases) 发布:

- `BeamEdge-Server-<version>-aarch64.tar.gz` — 运行包, 其中 `beamedge/` 目录结构与本地构建一致.
- `SHA256SUMS.txt` — tar 包的 SHA-256 校验和.

创建并推送发布 tag:

```bash
bash ./release.sh v1.0.0
```

在本地复现发布包(使用预编译模块和同一套准备脚本):

```bash
bash ./scripts/package_release.sh
```

> [!TIP]
> 使用 `precheckin --package` 触发 Pre-checkin 时, 会同时构建并上传发布包作为 workflow artifact.

完整调用关系, 工具链差异与兼容性检查见 [构建流程](build_pipeline_cn.md).

## 部署

```bash
sudo bash ./scripts/prepare/create_run_dir.sh  # 生成 beamedge/ 运行目录
# 将模型放到 beamedge/model/model.rknn
cd beamedge/
sudo bash ./scripts/setup/setup_all.sh         # 一键: 静态 IP + DHCP + 开机服务
# 或手动启动:
# sudo bash ./scripts/runtime/run_server.sh
```

`create_run_dir.sh` 会在仓库根目录生成 `beamedge/`(已被 Git 忽略), 并把服务器, `version.json`, `xdma.ko`, FFTW/RKNN 动态库, 配置文件和 `scripts/` 打包进去. 模型路径由 `configs/rknn_config.json` 配置.

`scripts/setup/setup_all.sh` 负责插线即用配置(静态 IP + dnsmasq DHCP + 开机服务); `build/scripts/` 也保留了分类后的板端脚本, 便于手动执行. 板端脚本位于 `beamedge/scripts/{runtime,setup,debug,update}/`.

## 配置

| 文件 | 说明 |
| :--- | :--- |
| `configs/hardware/fpga_config.json` | FPGA 总线地址, DMA 与寄存器布局 |
| `server_config.json` | TCP 端口, 最大负载, 队列长度, 升级端口与升级 token |
| `array_config.json` | 麦克风阵列坐标与 ADC 通道分配 |
| `fir_config.json` | FIR 滤波器参数 (`length` 必须为 2 的幂, 可通过 `set_fir_config` 配置) |
| `rknn_config.json` | 推理频率范围, 帧时长与模型路径 |
| `hybrid_default_config.json` | 采样率, 目标指向, 声速, DMA 缓冲等默认参数 |
| `logger_config.json` | 日志输出目录 |

## 网络协议

服务器使用帧式 TCP 协议: 默认 `8080` 端口提供 JSON 控制命令与波束形成/扫描/推理二进制数据流, 默认 `8081` 端口提供带 SHA-256 校验的服务器升级协议. 完整命令集, 错误码, 负载格式以及服务器升级/模型更新流程见 [协议](protocol_cmd_cn.md).

## FPGA 调试工具

先加载 XDMA 驱动, 再使用 `fpga_tool` 读写 FPGA 寄存器与内存:

```bash
sudo bash ./scripts/debug/mount_xdma.sh
```

详细用法见 [FPGA 工具使用说明](ug-fpga-tool_cn.md).

## 文档

- [构建与使用指南](build_and_usage_cn.md)
- [构建流程](build_pipeline_cn.md) - 本地构建与 GitHub Release 流程.
- [更新流程](update_flow_cn.md) - 服务器升级, 模型上传与阵列配置流程.
- [网络协议](protocol_cmd_cn.md)
- [FPGA 工具手册](ug-fpga-tool_cn.md)

---

_Shixuan Liu 2025_
