# 构建与使用指南

[← 返回项目主页](./README_cn.md)

<a href="./build_and_usage.md">English</a> &nbsp;|&nbsp; <b>简体中文</b>

本文描述 BeamEdge Server 的编译, 部署和运行流程. 协议细节见 [`protocol_cmd_cn.md`](protocol_cmd_cn.md), FPGA 调试工具见 [`ug-fpga-tool_cn.md`](ug-fpga-tool_cn.md).

## 1. 环境准备

- **开发机**: Linux x86_64, CMake >= 3.10, 支持 C++17 的 aarch64 交叉工具链.
- **目标板**: RK3568(ARM64), 可运行的 Linux 系统, 具备 XDMA 所需的 PCIe 环境.
- **内核**: 目标板内核源码及构建环境, 用于编译 `pcie/xdma` 驱动.
- **依赖**: Asio, Eigen, FFTW3, nlohmann/json, RKNN Runtime, spdlog 均已内置于 `3rdparty/`, 无需额外安装.

仅构建网络层测试时不需要目标板工具链和内核源码, 可直接在开发机上使用主机编译器.

## 2. 配置交叉编译工具链

编辑 [`cmake/rk3568_toolchain.cmake`](../cmake/rk3568_toolchain.cmake), 填写实际的交叉编译器路径:

```cmake
set(CMAKE_C_COMPILER   "/usr/local/arm/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-gcc")
set(CMAKE_CXX_COMPILER "/usr/local/arm/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-g++")
```

## 3. 配置 XDMA 驱动构建参数

编辑 [`build.sh`](../build.sh) 顶部的三个变量:

```shell
export XDMA_ARCH="arm64"
export XDMA_CROSS_COMPILE="/path/to/aarch64-linux-gnu-"
export XDMA_KERNEL_DIR="/path/to/rk356x/kernel"
```

## 4. 构建

在仓库根目录执行:

```bash
sudo bash ./build.sh --all       # XDMA 驱动 + 服务器 + FPGA 工具
sudo bash ./build.sh --xdma      # 仅 XDMA 驱动
sudo bash ./build.sh --server    # 仅服务器 + FPGA 工具
```

清理命令:

```bash
sudo bash ./build.sh --clean-all
sudo bash ./build.sh --clean-xdma
sudo bash ./build.sh --clean-server
```

构建产物:

```text
build/
├── server                    # 服务器可执行文件
├── tools/fpga-cli/fpga_tool  # FPGA 调试工具
├── xdma/xdma.ko              # XDMA 内核驱动
├── 3rdparty/fftw3/           # FFTW 动态库
└── scripts/                  # 板端脚本(net_config, setup_dhcp, setup_all 等)
```

`build.sh` 只负责调度 `scripts/` 下的共享脚本: `scripts/build/build_xdma.sh` 在本地编译内核模块, `scripts/build/build_server.sh` 编译服务器和 FPGA 工具(发布流程也复用), `scripts/prepare/copy_board_scripts.sh` 把运行时脚本复制到 `build/scripts/`, `scripts/prepare/create_run_dir.sh` 在构建产物齐全时生成运行目录. 完整调用关系, CI 流程和工具链差异见 [构建流程](build_pipeline_cn.md).

## 5. 生成运行目录

```bash
sudo bash ./scripts/prepare/create_run_dir.sh
```

该脚本会在仓库根目录(与 `build.sh` 同级)生成 `beamedge/` 目录, 包含:

```text
beamedge/
├── server                    # 服务器
├── version.json              # 发布版本, 架构, 内核 vermagic
├── xdma.ko                   # XDMA 驱动
├── configs/                  # JSON 配置
│   └── hardware/
│       └── fpga_config.json  # 与硬件绑定的 FPGA 配置 (升级时校验)
├── fftw3/                    # FFTW 动态库
├── rknpu2/                   # RKNN Runtime 动态库
├── model/                    # 推理模型目录
└── scripts/
    ├── runtime/
    │   └── run_server.sh     # 启动脚本
    ├── setup/
    │   ├── setup_all.sh      # 一键配置静态 IP + DHCP + 开机服务
    │   ├── net_config.sh     # 静态 IP 配置
    │   ├── setup_dhcp.sh     # dnsmasq DHCP 配置
    │   ├── install_server_service.sh # 服务器开机服务安装
    │   └── beamedge-server.service.template # systemd 服务单元模板
    ├── debug/
    │   └── mount_xdma.sh     # XDMA 驱动挂载(调试用)
    └── update/
        ├── apply_update.sh   # 独立服务器升级脚本
        └── beamedge-update-tool # C++ 校验/状态辅助工具 (JSON/SHA-256)
```

将 RKNN 模型放到 `beamedge/model/model.rknn`(或修改 `configs/rknn_config.json` 中的 `rknn-model.path`).

如果开发机挂载了 VMware 共享目录 `/mnt/hgfs/share-win`, 脚本会额外把 `beamedge/` 和 `fpga_tool` 拷贝到该目录, 方便传输到板端.

## 6. 配置板端网络(可选)

编辑 [`scripts/runtime/setup/net_config.sh`](../scripts/runtime/setup/net_config.sh) 中的网络参数. 直连默认值:

```shell
INTERFACE="eth0"
STATIC_IP="192.168.50.10"
NETMASK="255.255.255.0"
GATEWAY=""
DNS=""
```

在板端 `beamedge/` 目录执行:

```bash
sudo bash ./scripts/setup/net_config.sh
```

脚本会把原配置备份为 `/etc/network/interfaces.bak_beamedge`. 直连时 `GATEWAY`/`DNS` 留空, 脚本不会写入对应行.

### 6.1 插线即用(dnsmasq DHCP)

适用条件:

- 板子使用 systemd(`systemctl` 可用);
- `eth0` 直连上位机, 不接入办公室局域网;
- `dnsmasq` 已安装; 未安装时 `setup_all.sh` 会尝试用 apt/opkg/dnf/yum/apk 自动安装.

**一键完成(推荐)**, 在 `beamedge/` 运行目录下执行:

```bash
sudo bash ./scripts/setup/setup_all.sh
```

它会依次完成: 设置板子静态 IP(默认 `192.168.50.10/24`)→ 配置并启动 dnsmasq DHCP → 安装并启动 `beamedge-server.service`.

常用选项:

```bash
# 自定义网卡/IP(DHCP 池默认使用同一 /24 的 .100-.200)
sudo bash ./scripts/setup/setup_all.sh --iface eth0 --ip 192.168.50.10

# 只安装/设置, 不立即启动服务器
sudo bash ./scripts/setup/setup_all.sh --no-start

# 查看帮助
sudo bash ./scripts/setup/setup_all.sh --help
```

也可以按下面的步骤手动执行(与 `setup_all.sh` 等价):

```bash
# 1. 设置板子静态 IP(默认 192.168.50.10/24)
sudo bash ./scripts/setup/net_config.sh

# 2. 安装并启动 DHCP 服务(只监听 eth0, 地址池 .100-.200)
sudo bash ./scripts/setup/setup_dhcp.sh

# 3. 安装服务器开机自启服务
#    --start 表示安装后立即启动; 不加则只 enable, 开机后自动启动
sudo bash ./scripts/setup/install_server_service.sh "$(pwd)" --start
```

脚本会生成:

- `/etc/beamedge-dhcp.conf`: DHCP 配置;
- `/etc/systemd/system/beamedge-dhcp.service`: DHCP 开机服务;
- `/etc/systemd/system/beamedge-server.service`: 服务器开机服务.

DHCP 配置特点:

- 只服务 `eth0`, 使用 `port=0`, 不影响 dnsmasq 的 DNS 功能;
- 地址池 `192.168.50.100-192.168.50.200`, 租期 12h;
- 不下发默认网关和 DNS(`dhcp-option=3` / `6`), 避免影响 Windows 的 Wi-Fi/其他网络;
- 板子自身固定 IP `192.168.50.10`, 不在地址池内.

Windows 侧:

- 以太网适配器保持"自动获得 IP 地址";
- 插线后应获得 `192.168.50.100-200` 的地址;
- 客户端连接 `192.168.50.10:8080`(端口以 `configs/server_config.json` 为准).

验证:

```bash
ip -4 addr show eth0
systemctl status beamedge-dhcp.service
systemctl status beamedge-server.service
ss -lunp | grep ':67'
ss -ltnp | grep ':8080'
```

Windows:

```powershell
ipconfig /all                 # DHCP 服务器应为 192.168.50.10
Test-NetConnection 192.168.50.10 -Port 8080
```

注意:

- `scripts/runtime/run_server.sh` 和 `beamedge-server.service` 二选一, 不要同时启动, 否则 8080 端口冲突;
- 如果板子实际使用 NetworkManager/networkd, `scripts/setup/net_config.sh` 可能不生效, 请改用对应网络配置(见 README 网络说明), DHCP 仍可用 `scripts/setup/setup_dhcp.sh` 的独立 dnsmasq 服务;
- 如果启动失败, 查看 `journalctl -u beamedge-dhcp -n 50` 或 `journalctl -u beamedge-server -n 50`;
- 若修改板子 IP 或地址池, 优先使用 `scripts/setup/setup_all.sh --ip/--pool-start/--pool-end`; 手动执行脚本时, 需同时修改 `scripts/setup/net_config.sh` 和 `scripts/setup/setup_dhcp.sh` 顶部的变量.

## 7. 启动服务器

将 `beamedge/` 目录拷贝到板端任意位置, 进入目录后以 **root** 权限执行:

```bash
cd beamedge/
sudo bash ./scripts/runtime/run_server.sh
```

启动脚本会:

1. 卸载已加载的 `xdma` 模块;
2. 以 `interrupt_mode=3`(MSI-X)加载 `xdma.ko`;
3. 设置 FFTW/RKNN 动态库路径;
4. 将 7 个配置文件路径传给 `server` 并启动.

停止服务器时在运行终端按 `Ctrl+C` 即可; 驱动模块可用 `rmmod xdma` 卸载.

## 8. 配置文件

| 文件 | 说明 |
| :--- | :--- |
| `configs/hardware/fpga_config.json` | FPGA 总线地址, DMA 与寄存器布局 |
| `server_config.json` | TCP 端口, 最大负载, 数据/控制队列长度 |
| `array_config.json` | 麦克风阵列坐标与 ADC 通道分配 |
| `fir_config.json` | FIR 滤波器参数 (`length` 必须为 2 的幂, 可通过 `set_fir_config` 配置) |
| `rknn_config.json` | 推理频率范围, 帧时长, 模型路径 |
| `hybrid_default_config.json` | 采样率, 目标指向, 声速, DMA 缓冲等默认参数 |
| `logger_config.json` | 日志输出目录 |

## 9. 主机侧网络测试

网络层(`server/net/`)不依赖 FPGA/RKNN, 可在开发机上单独构建和测试:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target beamedge_mock_server beamedge_net_tests
ctest --test-dir build -R beamedge_net_tests --output-on-failure
```

启动 mock server:

```bash
./build/beamedge_mock_server --bind 127.0.0.1 --port 18080 --rate 2
```

## 10. FPGA 调试工具

先加载 XDMA 驱动, 再运行 `fpga_tool`:

```bash
sudo bash ./scripts/debug/mount_xdma.sh
./build/tools/fpga-cli/fpga_tool
```

详细命令见 [`ug-fpga-tool_cn.md`](ug-fpga-tool_cn.md).

## 11. 常见问题

- **`build.sh` 报内核路径错误**: 确认 `XDMA_KERNEL_DIR` 指向已配置, 已编译的目标内核源码树.
- **驱动加载失败**: 确认以 root 执行, 且 PCIe 设备已被系统识别; 可先执行 `rmmod xdma` 再重试.
- **启动时找不到动态库**: 确认 `beamedge/fftw3/` 与 `beamedge/rknpu2/` 存在; `scripts/runtime/run_server.sh` 会自动设置 `LD_LIBRARY_PATH`.
- **推理始终未启动**: 检查 `configs/rknn_config.json` 中的模型路径, 以及 DMA buffer 长度是否足够容纳一帧推理数据.
- **配置文件路径**: `scripts/runtime/run_server.sh` 会根据脚本位置定位 `beamedge/` 根目录并使用其中的 `./configs/`, 可通过修改脚本中的 7 个路径变量自定义.

## 12. GitHub 自动发布

发布流程定义在
[`.github/workflows/server-release.yml`](../.github/workflows/server-release.yml),
运行在 GitHub 托管的 `ubuntu-22.04` runner 上, 不占用本地开发虚拟机.

### 触发方式

唯一的触发条件是推送以 `v` 开头的 tag:

```yaml
on:
  push:
    tags:
      - "v*"
```

普通分支推送, Pull Request 或向 `main` 提交都**不会**触发发布.

发布前由 `scripts/verify_release.sh` 检查以下条件:

- tag 必须为 `v<version>`, 并与 `CMakeLists.txt` 中的
  `project(beamedge VERSION ...)` 一致.
- 发布说明文件 `docs/releases/<tag>.md` 必须存在.
- 预编译内核模块 `.github/prebuilt/xdma.ko` 必须存在且为 aarch64 模块.

例如版本 `1.0.0` 需要 tag `v1.0.0` 和文件 `docs/releases/v1.0.0.md`.

### 开发者流程

```bash
# 1. 合并发布 PR 并更新 main
git checkout main
git pull --rebase

# 2. 执行与 CI 相同的检查, 创建附注 tag 并推送
bash ./release.sh v1.0.0
```

`release.sh` 要求当前分支为干净的 `main`, 会先执行发布检查, 默认拒绝
移动已存在的 tag (需要覆盖时使用 `--force`), 并且只推送该 tag.

### GitHub Actions 流程

```text
git push origin v1.0.0
        |
        v
检出 tag 对应的提交
        |
        v
scripts/verify_release.sh (tag, 发布说明, 预编译模块)
        |
        v
安装或恢复 ARM GNU 8.3 aarch64 交叉工具链
        |
        v
scripts/package_release.sh
   - scripts/build/build_server.sh (编译 server + fpga_tool, 不编译内核模块)
   - scripts/prepare/create_run_dir.sh (用预编译 xdma.ko 生成 beamedge/)
   - tar czf + SHA256SUMS.txt
        |
        v
上传 workflow artifact
        |
        v
创建/更新 v1.0.0 的 GitHub Release
```

workflow 具有 `contents: write` 权限, 使用临时的 `GITHUB_TOKEN`, 不需要个人
访问令牌.

发布产物:

- `BeamEdge-Server-<version>-aarch64.tar.gz` - `beamedge/` 运行目录, 与
  `scripts/prepare/create_run_dir.sh` 在本地生成的目录结构一致.
- `SHA256SUMS.txt` - tar 包的 SHA-256.
- `docs/releases/<tag>.md` 中的发布说明.

同样的文件也会作为 GitHub Actions workflow artifact 上传.

### 内核模块

workflow 不编译 XDMA 内核模块, 也不需要目标内核源码树. 它直接打包
`.github/prebuilt/xdma.ko` (内核 `4.19.232`, aarch64). 本地根目录 `build.sh`
仍然是唯一编译内核模块的流程:

```bash
sudo bash ./build.sh --xdma
```

板端内核变化时, 先在本地重新编译模块, 替换 `.github/prebuilt/xdma.ko`,
再打 tag 发布.

### 本地复现发布产物

`scripts/package_release.sh` 与 workflow 使用同一脚本. 它编译到
`build-release/` 并使用预编译模块, 不会影响本地已有的 `build/` 和 `beamedge/`:

```bash
bash ./scripts/package_release.sh
```

如需使用本地编译的模块而不是预编译模块:

```bash
bash ./scripts/package_release.sh --xdma-ko ./build/xdma/xdma.ko
```

### 监控与重试

- 在仓库的 **Actions** 页面查看运行状态和日志.
- 在 **Releases** 页面查看已发布的版本和产物.
- 临时失败时使用 **Re-run jobs** 重试, 不需要重新创建 tag.
- 不要移动已发布的 tag. 源码变化时请创建新版本和新 tag.

---

_Shixuan Liu 2025_
