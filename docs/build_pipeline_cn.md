# 构建流程

[← 返回首页](README_cn.md)

<a href="./build_pipeline.md">English</a> &nbsp;|&nbsp; <b>简体中文</b>

本文说明 BeamEdge Server 在本地开发虚拟机和 GitHub Release workflow 中的构建过程,
以及 `scripts/` 下各脚本的调用关系. 板端部署与运行方式见
[构建与使用](build_and_usage_cn.md).

## 1. 脚本结构

```text
precheckin.sh                   # 触发/等待 PR 预检 workflow
release.sh                      # 创建并推送发布 tag
scripts/
├── build/
│   ├── build_xdma.sh           # 本地 XDMA 内核模块编译/清理
│   └── build_server.sh         # server + fpga_tool 的 CMake 编译/清理
├── prepare/
│   ├── copy_board_scripts.sh   # 拷贝运行时脚本
│   └── create_run_dir.sh       # 生成 beamedge/ 运行目录
├── runtime/                    # 拷贝到 beamedge/scripts/ 的板端脚本树
│   ├── runtime/run_server.sh
│   ├── setup/
│   │   ├── setup_all.sh
│   │   ├── net_config.sh
│   │   ├── setup_dhcp.sh
│   │   └── install_server_service.sh
│   ├── debug/mount_xdma.sh
│   └── update/apply_update.sh
├── package_release.sh          # 生成发布 tar 包
└── verify_release.sh           # 发布前检查
```

| 脚本 | 职责 | 调用方 |
| :--- | :--- | :--- |
| `scripts/build/build_xdma.sh` | 使用目标内核源码树编译/清理 XDMA 内核模块, 仅本地使用. | `build.sh` |
| `scripts/build/build_server.sh` | 用 CMake 交叉编译 `server` 与 `fpga_tool`, 支持 `--clean`. | `build.sh`, `package_release.sh` |
| `scripts/prepare/create_run_dir.sh` | 从构建产物生成 `beamedge/` 运行目录. | `build.sh`, `package_release.sh` |
| `scripts/prepare/copy_board_scripts.sh` | 把 `scripts/runtime/` 脚本树拷贝到指定目录. | `build.sh`, `create_run_dir.sh` |
| `scripts/runtime/` | 板端脚本树 (`runtime/`, `setup/`, `debug/`, `update/`), 构建时只拷贝, 不执行. | `copy_board_scripts.sh` |
| `scripts/package_release.sh` | 编译并打包 aarch64 发布 tar 包. | GitHub workflows, 也可手动执行 |
| `scripts/verify_release.sh` | 检查 tag, 工程版本, 发布说明与预编译模块. | Release workflow, `release.sh` |
| `release.sh` | 创建并推送附注 tag. | 开发者 |
| `precheckin.sh` | 等待当前提交的 Pre-checkin workflow 结果. | 开发者 |

## 2. 本地构建(开发虚拟机)

### 2.1 配置

本地入口是仓库根目录的 [`build.sh`](../build.sh). 顶部三个变量用于配置内核模块:

```bash
export XDMA_ARCH="arm64"
export XDMA_CROSS_COMPILE="/path/to/aarch64-linux-gnu-"
export XDMA_KERNEL_DIR="/path/to/rk356x/kernel"
```

`build.sh` 直接 export 这些变量, 由 `build_xdma.sh` 读取. 当前仓库把
`XDMA_CROSS_COMPILE` 指向 RK356x 预编译的 Linaro 6.3.1 工具链, 因此内核模块与
userspace server 使用不同的工具链.

userspace 编译使用
[`cmake/rk3568_toolchain.cmake`](../cmake/rk3568_toolchain.cmake), 默认路径是
本地 Linaro 7.5.0 工具链. Release workflow 会通过 `BEAMEDGE_C_COMPILER` 和
`BEAMEDGE_CXX_COMPILER` 覆盖这两个路径.

### 2.2 `build.sh --all`

```text
build.sh --all
├── build_xdma()
│   └── scripts/build/build_xdma.sh --build
│       ├── cd pcie/xdma
│       ├── make all ARCH=... CROSS_COMPILE=... BUILDSYSTEM_DIR=...
│       └── 把 xdma.ko 和内核目标文件移动到 build/xdma/
│
├── build_server()
│   └── scripts/build/build_server.sh
│       ├── cmake -S . -B build
│       │   -DCMAKE_TOOLCHAIN_FILE=cmake/rk3568_toolchain.cmake
│       ├── cmake --build build --parallel
│       └── 检查 build/server 与 build/tools/fpga-cli/fpga_tool
│
├── deploy_run_dir()
│   └── scripts/prepare/create_run_dir.sh
│       ├── 要求 build/xdma/xdma.ko, build/server,
│       │   build/tools/fpga-cli/fpga_tool 都存在
│       ├── 创建 beamedge/{configs,fftw3,rknpu2,model}
│       ├── 拷贝 xdma.ko, server, FFTW/RKNN 动态库与 configs
│       ├── scripts/prepare/copy_board_scripts.sh
│       │   --source scripts/runtime --output beamedge/scripts/
│       └── 若挂载 /mnt/hgfs/share-win, 再拷贝 beamedge/ 与 fpga_tool
│
└── copy_board_scripts()
    └── scripts/prepare/copy_board_scripts.sh
        --source scripts/runtime --output build/scripts
```

只有三个构建产物都存在时, `deploy_run_dir()` 才会生成 `beamedge/`. 因此单独执行
`build.sh --server` 而没有先执行 `build.sh --xdma` 时, 会跳过运行目录生成并打印提示.

### 2.3 其他命令

```text
build.sh --xdma         -> build_xdma + copy_board_scripts
build.sh --server       -> build_server + deploy_run_dir + copy_board_scripts
build.sh --clean-xdma   -> scripts/build/build_xdma.sh --clean
build.sh --clean-server -> scripts/build/build_server.sh --clean
build.sh --clean-all    -> clean_xdma + clean_server
build.sh --help         -> 帮助
```

### 2.4 本地产物

| 路径 | 说明 |
| :--- | :--- |
| `build/xdma/xdma.ko` | 本地编译的 XDMA 内核模块 |
| `build/server` | 服务器可执行文件 |
| `build/tools/fpga-cli/fpga_tool` | FPGA 调试工具 |
| `build/3rdparty/fftw3/` | CMake 编译出的 FFTW 动态库 |
| `build/scripts/` | 板端脚本副本 |
| `beamedge/` | 仓库根目录下的运行目录(Git 忽略) |

如果挂载了 `/mnt/hgfs/share-win`, 还会复制到
`/mnt/hgfs/share-win/beamedge/`, 并把 `fpga_tool` 复制到
`/mnt/hgfs/share-win/fpga_tool`.

## 3. GitHub Release Workflow

### 3.1 触发方式

workflow 定义在
[`.github/workflows/server-release.yml`](../.github/workflows/server-release.yml),
唯一触发条件是推送 `v*` tag:

```yaml
on:
  push:
    tags:
      - "v*"
```

推荐的开发者流程:

```bash
bash ./release.sh v1.0.0
```

`release.sh` 要求当前是干净的 `main` 分支, 执行与 CI 相同的发布检查, 创建附注
tag 并只推送该 tag. tag 推送后会启动 workflow.

### 3.2 调用关系

```text
.github/workflows/server-release.yml
├── actions/checkout
├── scripts/verify_release.sh
│   ├── tag 与 CMake 工程版本一致
│   ├── docs/releases/<tag>.md 存在且非空
│   └── .github/prebuilt/xdma.ko 存在且为 aarch64
├── 安装/缓存 ARM GNU 8.3 aarch64 交叉工具链
│   └── 设置 BEAMEDGE_C_COMPILER, BEAMEDGE_CXX_COMPILER
├── scripts/package_release.sh
│   ├── 从 tag 或 CMakeLists.txt 得到版本号
│   ├── 默认设置 BEAMEDGE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc -Wl,--allow-shlib-undefined
│   ├── scripts/build/build_server.sh
│   │   └── cmake -S . -B build-release (通过环境变量覆盖工具链)
│   ├── scripts/prepare/create_run_dir.sh
│   │   --build-dir build-release
│   │   --xdma-ko .github/prebuilt/xdma.ko
│   │   --output build-release/staging/beamedge
│   │   --no-share
│   │   └── scripts/prepare/copy_board_scripts.sh
│   ├── tar -C build-release/staging -czf dist/BeamEdge-Server-<version>-aarch64.tar.gz beamedge
│   └── sha256sum -> dist/SHA256SUMS.txt
├── actions/upload-artifact
└── softprops/action-gh-release
```

workflow 不会调用 `scripts/build/build_xdma.sh`, 也不需要目标内核源码树. 包里的
内核模块直接来自 `.github/prebuilt/xdma.ko`.

### 3.3 工具链与链接参数

| 配置 | 值 |
| :--- | :--- |
| C 编译器 | ARM GNU 8.3-2019.03 `aarch64-linux-gnu-gcc` |
| C++ 编译器 | ARM GNU 8.3-2019.03 `aarch64-linux-gnu-g++` |
| C++ 运行时 | `-static-libstdc++ -static-libgcc` |
| 共享库符号 | `-Wl,--allow-shlib-undefined`(`librknnrt.so` 的 C++ 符号在板端由 libstdc++ 解析) |
| filesystem 库 | `-lstdc++fs`(GCC 8 中仍是独立库) |
| 构建目录 | `build-release/` |
| 暂存目录 | `build-release/staging/beamedge/` |

workflow 会缓存工具链压缩包. 编译器路径通过 `BEAMEDGE_C_COMPILER` 和
`BEAMEDGE_CXX_COMPILER` 传入, 工具链文件会优先使用它们, 而不是本地默认路径.
缓存与安装步骤通过
[`.github/actions/install-aarch64-toolchain`](../.github/actions/install-aarch64-toolchain)
与 Pre-checkin workflow 共用.

### 3.4 发布产物

| 路径 | 说明 |
| :--- | :--- |
| `dist/BeamEdge-Server-<version>-aarch64.tar.gz` | 根目录为 `beamedge/` 的 tar 包 |
| `dist/SHA256SUMS.txt` | tar 包的 SHA-256 |
| `docs/releases/<tag>.md` | 作为 GitHub Release 正文的发布说明 |

同样的文件也会作为 GitHub Actions workflow artifact 上传. tar 包内的 `beamedge/`
目录结构与本地构建一致, 区别只在编译器和链接方式.

## 4. PR 预检构建

Pre-checkin 不再随每次 push 自动运行, 而是按需触发:

- 在 PR 评论区输入 `precheckin`
- 运行 `./precheckin.sh`
- 在 Actions 页面手动运行 workflow

评论命令由
[`.github/workflows/precheckin-command.yml`](../.github/workflows/precheckin-command.yml)
处理. 它只接受同仓库 PR 上 `OWNER`, `MEMBER` 或 `COLLABORATOR` 的评论, 然后
触发 [`precheckin.yml`](../.github/workflows/precheckin.yml).

```text
precheckin
precheckin --package
precheckin --skip-test
precheckin --docs-only
precheckin --skip-test --package
```

默认情况下 Pre-checkin 只构建 server 和 FPGA 工具, 不打包, 不生成发布产物. 加上
`--package` 才会继续生成 `beamedge/` 目录, `dist/BeamEdge-Server-<version>-aarch64.tar.gz`
和 `SHA256SUMS.txt`, 并上传为 workflow artifact.

`--skip-test` 会作为 `skip_test` 传给 workflow, 当前不改变行为, 保留给后续开发.

`--docs-only` 会跳过编译: 检查相对 `origin/main` 的 diff, 只有所有改动都在
`docs/` 下时才通过; 否则运行失败并上报失败状态. 工具链, 打包和 artifact 步骤
都会跳过.

workflow 会先在检出的提交上写入 **`Pre-checkin`** commit status, 状态为
`pending`; 运行结束后再更新为 `success` 或 `failure`. 因此 Pull Request 的
Checks 页面在运行过程中就能看到进度. 同时会创建 `Pre-checkin (details)`
Check Run, 链接到同一次 Actions 运行.

`main` ruleset 要求最新提交上存在该状态, 新 push 会让旧检查失效, 必须重新评论
`precheckin` 或运行脚本, 通过后才能合入. workflow 不会自动重跑.

在分支上:

```bash
# 触发并等待当前分支
bash ./precheckin.sh

# 先推送分支, 再触发并等待
bash ./precheckin.sh --push

# 同时生成并上传发布包
bash ./precheckin.sh --package

# 保留参数也可以传入
bash ./precheckin.sh --skip-test --docs-only
```

workflow 使用与发布流程相同的工具链和 `scripts/package_release.sh`, 但不校验
发布 tag, 也不发布 Release. 默认的仅构建路径给脚本传 `--build-only`; 只有启用
`package` 时才把 `dist/*.tar.gz` 和 `dist/SHA256SUMS.txt` 上传为
`beamedge-server-precheck` artifact.

工具链缓存与安装步骤位于
[`.github/actions/install-aarch64-toolchain`](../.github/actions/install-aarch64-toolchain),
由两个 workflow 共用. 如果以后启用 Merge Queue, 还需要重新加入
`merge_group` 触发和自动触发路径.

## 5. 共用步骤与差异

共用脚本:

```text
scripts/build/build_server.sh
scripts/prepare/create_run_dir.sh
scripts/prepare/copy_board_scripts.sh
scripts/verify_release.sh
```

| 项目 | 本地 `build.sh` | GitHub workflow |
| :--- | :--- | :--- |
| XDMA 模块 | 由 `build_xdma.sh` 现场编译 | 使用 `.github/prebuilt/xdma.ko` |
| 构建目录 | `build/` | `build-release/` |
| 编译器 | Linaro 7.5.0(工具链文件默认值) | ARM GNU 8.3(环境变量覆盖) |
| C++ 运行时 | 动态 libstdc++ | 静态 libstdc++/libgcc |
| `beamedge/` 输出 | `<repo>/beamedge/` | `build-release/staging/beamedge/` |
| VMware 共享目录 | 挂载时自动复制 | `--no-share`, 不复制 |
| 最终产物 | `build/` + `beamedge/` | `dist/*.tar.gz` + `SHA256SUMS.txt` |

## 6. 运行兼容性说明

本地和 CI 的二进制并不完全相同, 因为编译器和链接方式不同:

- 之前编译并部署的 server 二进制只要求 `GLIBC_2.17` 和 `GLIBCXX_3.4.22`.
- CI 静态链接 libstdc++/libgcc, server 本身不再依赖板端 libstdc++ 版本. 随包的
  `librknnrt.so` 仍要求板端提供兼容的 libstdc++; 旧 server 能运行说明板端已经具备.
- 剩余的主要兼容性问题是 CI 产物要求的 glibc 符号版本. 可在开发虚拟机检查:

```bash
aarch64-linux-gnu-readelf -V build-release/server \
    | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1
```

再与板端对比:

```bash
getconf GNU_LIBC_VERSION
```

如果板端版本低于二进制要求, 请使用与板端 rootfs 匹配的工具链重新编译, 或直接
使用本地编译的包.

## 7. 快速参考

```bash
# 本地: 内核模块 + server + fpga_tool + beamedge/
sudo bash ./build.sh --all

# 本地: 只编译 server + fpga_tool
sudo bash ./build.sh --server

# 本地复现 CI 发布包(使用预编译内核模块)
bash ./scripts/package_release.sh

# 检查发布条件
bash ./scripts/verify_release.sh v1.0.0

# 打 tag 并推送, 触发 release workflow
bash ./release.sh v1.0.0
```
