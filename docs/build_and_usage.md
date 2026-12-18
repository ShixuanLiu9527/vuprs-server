# Build and Usage Guide

[← Back to home](../README.md)

<b>English</b> &nbsp;|&nbsp; <a href="./build_and_usage_cn.md">简体中文</a>

This document describes the compilation, deployment and running workflow of BeamEdge Server. For protocol details see [`protocol_cmd.md`](protocol_cmd.md), and for the FPGA debug tool see [`ug-fpga-tool.md`](ug-fpga-tool.md).

## 1. Environment Preparation

- **Development host**: Linux x86_64, CMake >= 3.10, and an aarch64 cross toolchain supporting C++17.
- **Target board**: RK3568 (ARM64), a working Linux system with the PCIe environment required by XDMA.
- **Kernel**: kernel sources and build environment for the target board, used to compile the `pcie/xdma` driver.
- **Dependencies**: Asio, Eigen, FFTW3, nlohmann/json, RKNN Runtime and spdlog are all bundled under `3rdparty/`; no additional installation is required.

Building only the network-layer tests does not require the target-board toolchain or kernel sources; the host compiler on the development machine can be used directly.

## 2. Configure the Cross-compilation Toolchain

Edit [`cmake/rk3568_toolchain.cmake`](../cmake/rk3568_toolchain.cmake) and fill in the actual cross-compiler paths:

```cmake
set(CMAKE_C_COMPILER   "/usr/local/arm/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-gcc")
set(CMAKE_CXX_COMPILER "/usr/local/arm/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-g++")
```

## 3. Configure XDMA Driver Build Parameters

Edit the three variables at the top of [`build.sh`](../build.sh):

```shell
export XDMA_ARCH="arm64"
export XDMA_CROSS_COMPILE="/path/to/aarch64-linux-gnu-"
export XDMA_KERNEL_DIR="/path/to/rk356x/kernel"
```

## 4. Build

Run from the repository root:

```bash
sudo bash ./build.sh --all       # XDMA driver + server + FPGA tool
sudo bash ./build.sh --xdma      # XDMA driver only
sudo bash ./build.sh --server    # server + FPGA tool only
```

Clean commands:

```bash
sudo bash ./build.sh --clean-all
sudo bash ./build.sh --clean-xdma
sudo bash ./build.sh --clean-server
```

Build artifacts:

```text
build/
├── server                    # Server executable
├── tools/fpga-cli/fpga_tool  # FPGA debug tool
├── xdma/xdma.ko              # XDMA kernel driver
├── 3rdparty/fftw3/           # FFTW shared libraries
└── scripts/                  # Board-side scripts (net_config, setup_dhcp, setup_all, etc.)
```

`build.sh` only orchestrates the shared scripts under `scripts/`: `scripts/build/build_xdma.sh` compiles the kernel module locally, `scripts/build/build_server.sh` builds the server and FPGA tool (also used by the release workflow), `scripts/prepare/copy_board_scripts.sh` copies the runtime scripts to `build/scripts/`, and `scripts/prepare/create_run_dir.sh` generates the runtime directory when all build artifacts are present. See [Build Pipeline](build_pipeline.md) for the complete call graph, CI flow and toolchain differences.

## 5. Generate the Runtime Directory

```bash
sudo bash ./scripts/prepare/create_run_dir.sh
```

This script generates the `beamedge/` directory at the repository root (next to `build.sh`), containing:

```text
beamedge/
├── server                    # Server
├── version.json              # Release version, arch, kernel_vermagic
├── xdma.ko                   # XDMA driver
├── configs/                  # JSON configuration files
│   └── hardware/
│       └── fpga_config.json  # Hardware-linked FPGA config (validated on update)
├── fftw3/                    # FFTW shared libraries
├── rknpu2/                   # RKNN Runtime shared libraries
├── model/                    # Inference model directory
└── scripts/
    ├── runtime/
    │   └── run_server.sh     # Startup script
    ├── setup/
    │   ├── setup_all.sh      # One-key setup: static IP + DHCP + boot services
    │   ├── net_config.sh     # Static IP configuration
    │   ├── setup_dhcp.sh     # dnsmasq DHCP configuration
    │   ├── install_server_service.sh # Server boot service installation
    │   └── beamedge-server.service.template # systemd service unit template
    ├── debug/
    │   └── mount_xdma.sh     # XDMA driver mount (for debugging)
    └── update/
        ├── apply_update.sh   # Independent server updater
        └── beamedge-update-tool # C++ verifier/state helper (JSON/SHA-256)
```

Place the RKNN model at `beamedge/model/model.rknn` (or modify `rknn-model.path` in `configs/rknn_config.json`).

If the development machine has the VMware shared directory `/mnt/hgfs/share-win` mounted, the script additionally copies `beamedge/` and `fpga_tool` to that directory, making it easier to transfer them to the board.

## 6. Configure Board-side Networking (Optional)

Edit the network parameters in [`scripts/runtime/setup/net_config.sh`](../scripts/runtime/setup/net_config.sh). Default values for a direct connection:

```shell
INTERFACE="eth0"
STATIC_IP="192.168.50.10"
NETMASK="255.255.255.0"
GATEWAY=""
DNS=""
```

In the board-side `beamedge/` directory, run:

```bash
sudo bash ./scripts/setup/net_config.sh
```

The script backs up the original configuration to `/etc/network/interfaces.bak_beamedge`. For a direct connection, leave `GATEWAY`/`DNS` empty and the script will not write the corresponding lines.

### 6.1 Plug-and-play (dnsmasq DHCP)

Applicable conditions:

- The board uses systemd (`systemctl` is available);
- `eth0` is directly connected to the host computer and is not connected to the office LAN;
- `dnsmasq` is installed; if it is not, `setup_all.sh` attempts to install it automatically via apt/opkg/dnf/yum/apk.

**One-key setup (recommended)**, run in the `beamedge/` runtime directory:

```bash
sudo bash ./scripts/setup/setup_all.sh
```

It performs the following in order: set the board's static IP (default `192.168.50.10/24`) → configure and start dnsmasq DHCP → install and start `beamedge-server.service`.

Common options:

```bash
# Custom interface/IP (the DHCP pool defaults to .100-.200 in the same /24)
sudo bash ./scripts/setup/setup_all.sh --iface eth0 --ip 192.168.50.10

# Only install/configure, do not start the server immediately
sudo bash ./scripts/setup/setup_all.sh --no-start

# Show help
sudo bash ./scripts/setup/setup_all.sh --help
```

You can also perform the steps manually as follows (equivalent to `setup_all.sh`):

```bash
# 1. Set the board's static IP (default 192.168.50.10/24)
sudo bash ./scripts/setup/net_config.sh

# 2. Install and start the DHCP service (listens on eth0 only, address pool .100-.200)
sudo bash ./scripts/setup/setup_dhcp.sh

# 3. Install the server boot service
#    --start starts it immediately after installation; without it the service is only enabled and starts on boot
sudo bash ./scripts/setup/install_server_service.sh "$(pwd)" --start
```

The scripts generate:

- `/etc/beamedge-dhcp.conf`: DHCP configuration;
- `/etc/systemd/system/beamedge-dhcp.service`: DHCP boot service;
- `/etc/systemd/system/beamedge-server.service`: server boot service.

DHCP configuration characteristics:

- Serves `eth0` only, using `port=0`, so dnsmasq's DNS functionality is unaffected;
- Address pool `192.168.50.100-192.168.50.200`, lease time 12h;
- No default gateway or DNS is handed out (`dhcp-option=3` / `6`), avoiding any impact on Windows Wi-Fi/other networks;
- The board itself keeps the fixed IP `192.168.50.10`, which is outside the address pool.

On the Windows side:

- Keep the Ethernet adapter set to "Obtain an IP address automatically";
- After plugging in the cable, it should obtain an address in `192.168.50.100-200`;
- Clients connect to `192.168.50.10:8080` (the port is defined in `configs/server_config.json`).

Verification:

```bash
ip -4 addr show eth0
systemctl status beamedge-dhcp.service
systemctl status beamedge-server.service
ss -lunp | grep ':67'
ss -ltnp | grep ':8080'
```

Windows:

```powershell
ipconfig /all                 # DHCP server should be 192.168.50.10
Test-NetConnection 192.168.50.10 -Port 8080
```

Notes:

- Use either `scripts/runtime/run_server.sh` or `beamedge-server.service`, not both, otherwise port 8080 will conflict;
- If the board actually uses NetworkManager/networkd, `scripts/setup/net_config.sh` may not take effect; use the corresponding network configuration instead (see the networking notes in the README). DHCP can still use the standalone dnsmasq service from `scripts/setup/setup_dhcp.sh`;
- If startup fails, check `journalctl -u beamedge-dhcp -n 50` or `journalctl -u beamedge-server -n 50`;
- If you change the board IP or address pool, prefer `scripts/setup/setup_all.sh --ip/--pool-start/--pool-end`; when running the scripts manually, modify the variables at the top of both `scripts/setup/net_config.sh` and `scripts/setup/setup_dhcp.sh`.

## 7. Start the Server

Copy the `beamedge/` directory to any location on the board, enter the directory and run with **root** privileges:

```bash
cd beamedge/
sudo bash ./scripts/runtime/run_server.sh
```

The startup script:

1. Unloads any already-loaded `xdma` module;
2. Loads `xdma.ko` with `interrupt_mode=3` (MSI-X);
3. Sets the FFTW/RKNN shared library paths;
4. Passes the paths of the 7 configuration files to `server` and starts it.

To stop the server, press `Ctrl+C` in the running terminal; the driver module can be unloaded with `rmmod xdma`.

## 8. Configuration Files

| File | Purpose |
| :--- | :--- |
| `configs/hardware/fpga_config.json` | FPGA bus addresses, DMA and register layout |
| `server_config.json` | TCP port, maximum payload, data/control queue depths |
| `array_config.json` | Microphone array geometry and ADC channel assignment |
| `fir_config.json` | FIR filter parameters (power-of-two `length` configurable via `set_fir_config`) |
| `rknn_config.json` | Inference frequency range, frame time and model path |
| `hybrid_default_config.json` | Default parameters such as sampling rate, target direction, wave velocity and DMA buffers |
| `logger_config.json` | Log output directories |

## 9. Host-side Network Tests

The network layer (`server/net/`) does not depend on FPGA/RKNN and can be built and tested independently on the development machine:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target beamedge_mock_server beamedge_net_tests
ctest --test-dir build -R beamedge_net_tests --output-on-failure
```

Start the mock server:

```bash
./build/beamedge_mock_server --bind 127.0.0.1 --port 18080 --rate 2
```

## 10. FPGA Debug Tool

Load the XDMA driver first, then run `fpga_tool`:

```bash
sudo bash ./scripts/debug/mount_xdma.sh
./build/tools/fpga-cli/fpga_tool
```

See [`ug-fpga-tool.md`](ug-fpga-tool.md) for detailed commands.

## 11. FAQ

- **`build.sh` reports a kernel path error**: make sure `XDMA_KERNEL_DIR` points to a configured, compiled target kernel source tree.
- **Driver fails to load**: make sure you are running as root and that the PCIe device is recognized by the system; you can run `rmmod xdma` first and then retry.
- **Shared libraries not found at startup**: make sure `beamedge/fftw3/` and `beamedge/rknpu2/` exist; `scripts/runtime/run_server.sh` sets `LD_LIBRARY_PATH` automatically.
- **Inference never starts**: check the model path in `configs/rknn_config.json`, and whether the DMA buffer length is sufficient to hold one frame of inference data.
- **Configuration file paths**: `scripts/runtime/run_server.sh` resolves the `beamedge/` root from its own location and uses `./configs/` inside it; customize it by modifying the 7 path variables in the script.

## 12. Automated GitHub Release

The release workflow is defined in
[`.github/workflows/server-release.yml`](../.github/workflows/server-release.yml).
It runs on a GitHub-hosted `ubuntu-22.04` runner, not on the development VM.

### Trigger

The only trigger is a pushed Git tag whose name starts with `v`:

```yaml
on:
  push:
    tags:
      - "v*"
```

A normal branch push, a pull request or a commit to `main` does **not** start a
release.

Release preconditions, checked by `scripts/verify_release.sh` before building:

- The tag must be `v<version>` and match `project(beamedge VERSION ...)` in
  `CMakeLists.txt`.
- The release notes file must exist at `docs/releases/<tag>.md`.
- The prebuilt kernel module `.github/prebuilt/xdma.ko` must exist and be an
  aarch64 module.

For example, version `1.0.0` requires tag `v1.0.0` and file
`docs/releases/v1.0.0.md`.

### Developer flow

```bash
# 1. Merge the release PR and update main
git checkout main
git pull --rebase

# 2. Run the same checks as CI, create the annotated tag and push it
bash ./release.sh v1.0.0
```

`release.sh` requires a clean `main` branch, runs the release checks,
refuses to move an existing tag unless `--force` is passed, and pushes only the
tag.

### GitHub Actions flow

```text
git push origin v1.0.0
        |
        v
Checkout the tagged commit
        |
        v
scripts/verify_release.sh (tag, notes, prebuilt module)
        |
        v
Install or restore ARM GNU 8.3 aarch64 cross toolchain
        |
        v
scripts/package_release.sh
   - scripts/build/build_server.sh (server + fpga_tool, no kernel module)
   - scripts/prepare/create_run_dir.sh (stage beamedge/ with the prebuilt xdma.ko)
   - tar czf + SHA256SUMS.txt
        |
        v
Upload the workflow artifact
        |
        v
Create/update the GitHub Release for v1.0.0
```

The workflow has `contents: write` permission and uses the temporary
`GITHUB_TOKEN`; no personal access token is required.

Release assets:

- `BeamEdge-Server-<version>-aarch64.tar.gz` - the `beamedge/` runtime directory
  (the same layout produced by `scripts/prepare/create_run_dir.sh`).
- `SHA256SUMS.txt` - SHA-256 of the tarball.
- Release notes from `docs/releases/<tag>.md`.

The same files are also uploaded as a GitHub Actions workflow artifact.

### Kernel module

The workflow never compiles the XDMA kernel module and does not need the
target kernel tree. It packages the prebuilt module from
`.github/prebuilt/xdma.ko` (kernel `4.19.232`, aarch64). The local root
`build.sh` is still the only flow that compiles the module:

```bash
sudo bash ./build.sh --xdma
```

When the board kernel changes, rebuild the module locally and replace
`.github/prebuilt/xdma.ko` before tagging a release.

### Reproduce the release package locally

`scripts/package_release.sh` is the same script the workflow runs. It builds
into `build-release/` and uses the prebuilt module, so it does not touch the
local `build/` and `beamedge/` outputs:

```bash
bash ./scripts/package_release.sh
```

To use a locally compiled module instead of the prebuilt one:

```bash
bash ./scripts/package_release.sh --xdma-ko ./build/xdma/xdma.ko
```

### Monitor and retry

- Open the repository's **Actions** tab to watch the run and inspect logs.
- Open the **Releases** page to see the published release and assets.
- If a transient failure occurs, use **Re-run jobs**; the tag does not need to
  be recreated.
- Do not move a published tag. If the source changes, create a new version and
  a new tag.

---

_Shixuan Liu 2025_
