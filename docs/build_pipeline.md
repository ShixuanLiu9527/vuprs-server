# Build Pipeline

[← Back to home](../README.md)

<b>English</b> &nbsp;|&nbsp; <a href="./build_pipeline_cn.md">简体中文</a>

This document describes how BeamEdge Server is built locally in the development
VM and by the GitHub release workflow, and how the scripts under `scripts/`
call each other. For board deployment and runtime usage see
[Build and Usage](build_and_usage.md).

## 1. Script Layout

```text
precheckin.sh                   # run/wait for the pre-checkin workflow
release.sh                      # create and push the release tag
scripts/
├── build/
│   ├── build_xdma.sh           # local XDMA kernel module build/clean
│   └── build_server.sh         # server + fpga_tool CMake build/clean
├── prepare/
│   ├── copy_board_scripts.sh   # copy the runtime scripts
│   └── create_run_dir.sh       # generate the beamedge/ runtime directory
├── runtime/                    # scripts tree copied to beamedge/scripts/
│   ├── runtime/run_server.sh
│   ├── setup/
│   │   ├── setup_all.sh
│   │   ├── net_config.sh
│   │   ├── setup_dhcp.sh
│   │   └── install_server_service.sh
│   ├── debug/mount_xdma.sh
│   └── update/apply_update.sh
├── package_release.sh          # build the release tarball
└── verify_release.sh           # release preflight checks
```

| Script | Responsibility | Called by |
| :--- | :--- | :--- |
| `scripts/build/build_xdma.sh` | Compile or clean the XDMA kernel module against the target kernel tree. Local only. | `build.sh` |
| `scripts/build/build_server.sh` | Cross-compile `server` and `fpga_tool` with CMake. Also supports `--clean`. | `build.sh`, `package_release.sh` |
| `scripts/prepare/create_run_dir.sh` | Generate the `beamedge/` runtime directory from build outputs. | `build.sh`, `package_release.sh` |
| `scripts/prepare/copy_board_scripts.sh` | Copy the `scripts/runtime/` tree to an output directory. | `build.sh`, `create_run_dir.sh` |
| `scripts/runtime/` | Board-side scripts tree (`runtime/`, `setup/`, `debug/`, `update/`). Copied, not executed, during a build. | `copy_board_scripts.sh` |
| `scripts/package_release.sh` | Build and package the aarch64 release tarball. | GitHub workflows, or manually |
| `scripts/verify_release.sh` | Check tag, project version, release notes and the prebuilt module. | Release workflow, `release.sh` |
| `release.sh` | Create and push an annotated release tag. | Developer |
| `precheckin.sh` | Wait for the Pre-checkin workflow run for the current commit. | Developer |

## 2. Local Build (Development VM)

### 2.1 Configuration

The local entry point is the repository-root [`build.sh`](../build.sh). Its
top section configures the kernel module build:

```bash
export XDMA_ARCH="arm64"
export XDMA_CROSS_COMPILE="/path/to/aarch64-linux-gnu-"
export XDMA_KERNEL_DIR="/path/to/rk356x/kernel"
```

`build.sh` exports these variables directly, and `build_xdma.sh` reads them.
The repository currently points `XDMA_CROSS_COMPILE` at the RK356x prebuilt
Linaro 6.3.1 toolchain, so the kernel module and the userspace server use
different toolchains.

The userspace build uses [`cmake/rk3568_toolchain.cmake`](../cmake/rk3568_toolchain.cmake).
Its default compiler paths are the local Linaro 7.5.0 toolchain. The release
workflow overrides them through `BEAMEDGE_C_COMPILER` and `BEAMEDGE_CXX_COMPILER`.

### 2.2 `build.sh --all`

```text
build.sh --all
├── build_xdma()
│   └── scripts/build/build_xdma.sh --build
│       ├── cd pcie/xdma
│       ├── make all ARCH=... CROSS_COMPILE=... BUILDSYSTEM_DIR=...
│       └── move xdma.ko and kernel objects to build/xdma/
│
├── build_server()
│   └── scripts/build/build_server.sh
│       ├── cmake -S . -B build
│       │   -DCMAKE_TOOLCHAIN_FILE=cmake/rk3568_toolchain.cmake
│       ├── cmake --build build --parallel
│       └── verify build/server and build/tools/fpga-cli/fpga_tool
│
├── deploy_run_dir()
│   └── scripts/prepare/create_run_dir.sh
│       ├── require build/xdma/xdma.ko, build/server, build/tools/fpga-cli/fpga_tool
│       ├── create beamedge/{configs,fftw3,rknpu2,model}
│       ├── copy xdma.ko, server, FFTW/RKNN libraries and configs
│       ├── scripts/prepare/copy_board_scripts.sh
│       │   --source scripts/runtime --output beamedge/scripts/
│       └── if /mnt/hgfs/share-win is mounted, copy beamedge/ and fpga_tool there
│
└── copy_board_scripts()
    └── scripts/prepare/copy_board_scripts.sh
        --source scripts/runtime --output build/scripts
```

`deploy_run_dir()` only generates `beamedge/` when all three build artifacts
exist. Running `build.sh --server` without a previous `build.sh --xdma` therefore
skips runtime-directory generation and prints a note.

### 2.3 Other commands

```text
build.sh --xdma         -> build_xdma + copy_board_scripts
build.sh --server       -> build_server + deploy_run_dir + copy_board_scripts
build.sh --clean-xdma   -> scripts/build/build_xdma.sh --clean
build.sh --clean-server -> scripts/build/build_server.sh --clean
build.sh --clean-all    -> clean_xdma + clean_server
build.sh --help         -> usage
```

### 2.4 Local artifacts

| Path | Description |
| :--- | :--- |
| `build/xdma/xdma.ko` | XDMA kernel module compiled locally |
| `build/server` | Server executable |
| `build/tools/fpga-cli/fpga_tool` | FPGA debug tool |
| `build/3rdparty/fftw3/` | FFTW shared libraries built by CMake |
| `build/scripts/` | Copy of the board scripts |
| `beamedge/` | Runtime directory at the repository root (Git-ignored) |

When `/mnt/hgfs/share-win` is mounted, the same `beamedge/` tree is also copied to
`/mnt/hgfs/share-win/beamedge/`, and `fpga_tool` to
`/mnt/hgfs/share-win/fpga_tool`.

## 3. GitHub Release Workflow

### 3.1 Trigger

The workflow is [`.github/workflows/server-release.yml`](../.github/workflows/server-release.yml).
Its only trigger is a pushed `v*` tag:

```yaml
on:
  push:
    tags:
      - "v*"
```

The recommended developer flow is:

```bash
bash ./release.sh v1.0.0
```

`release.sh` requires a clean `main`, runs the same release checks as CI,
creates an annotated tag and pushes only that tag. Pushing the tag starts the
workflow.

### 3.2 Call graph

```text
.github/workflows/server-release.yml
├── actions/checkout
├── scripts/verify_release.sh
│   ├── tag matches CMake project VERSION
│   ├── docs/releases/<tag>.md exists and is non-empty
│   └── .github/prebuilt/xdma.ko exists and is aarch64
├── install/cache ARM GNU 8.3 aarch64 cross toolchain
│   └── set BEAMEDGE_C_COMPILER, BEAMEDGE_CXX_COMPILER
├── scripts/package_release.sh
│   ├── derive version from the tag or CMakeLists.txt
│   ├── default BEAMEDGE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc -Wl,--allow-shlib-undefined
│   ├── scripts/build/build_server.sh
│   │   └── cmake -S . -B build-release (toolchain env overrides)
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

The workflow never calls `scripts/build/build_xdma.sh` and does not need the
target kernel tree. The kernel module in the package is
`.github/prebuilt/xdma.ko`.

### 3.3 Toolchain and link flags

| Setting | Value |
| :--- | :--- |
| C compiler | ARM GNU 8.3-2019.03 `aarch64-linux-gnu-gcc` |
| C++ compiler | ARM GNU 8.3-2019.03 `aarch64-linux-gnu-g++` |
| C++ runtime | `-static-libstdc++ -static-libgcc` |
| Shared-library symbols | `-Wl,--allow-shlib-undefined` (`librknnrt.so` resolves its C++ symbols from the target libstdc++ at runtime) |
| Filesystem library | `-lstdc++fs` (GCC 8 keeps it separate) |
| Build directory | `build-release/` |
| Staging directory | `build-release/staging/beamedge/` |

The toolchain archive is cached by the workflow. The compiler paths are passed
through `BEAMEDGE_C_COMPILER` and `BEAMEDGE_CXX_COMPILER`, which the toolchain file
prefers over its local defaults. The cache and install steps are shared with
the pre-checkin workflow through
[`.github/actions/install-aarch64-toolchain`](../.github/actions/install-aarch64-toolchain).

### 3.4 Release artifacts

| Path | Description |
| :--- | :--- |
| `dist/BeamEdge-Server-<version>-aarch64.tar.gz` | Tarball whose root is `beamedge/` |
| `dist/SHA256SUMS.txt` | SHA-256 of the tarball |
| `docs/releases/<tag>.md` | Release notes used as the Release body |

The same files are uploaded as a GitHub Actions workflow artifact. The tarball
contains the same `beamedge/` layout as a local build; only the compiler and link
settings differ.

## 4. Pre-checkin Build

Pre-checkin runs on demand, not on every push. Trigger it by commenting
`precheckin` on a pull request, running `./precheckin.sh`, or starting the
workflow manually from the Actions tab.

The comment command is handled by
[`.github/workflows/precheckin-command.yml`](../.github/workflows/precheckin-command.yml).
It accepts comments from `OWNER`, `MEMBER` or `COLLABORATOR` on same-repo pull
requests and dispatches
[`precheckin.yml`](../.github/workflows/precheckin.yml).

```text
precheckin
precheckin --package
precheckin --skip-test
precheckin --docs-only
precheckin --skip-test --package
```

By default Pre-checkin builds the server and FPGA tool but skips packaging, so
no package artifact is produced. `--package` additionally stages `beamedge/`,
creates `dist/BeamEdge-Server-<version>-aarch64.tar.gz` and `SHA256SUMS.txt`, and
uploads them as workflow artifacts.

`--skip-test` is passed to the workflow as `skip_test` and currently has no
effect; it is reserved for future use.

`--docs-only` skips the build. It checks the diff against `origin/main` and
passes only when every changed path is under `docs/`; otherwise the run fails
and posts a failure status. The toolchain, package and artifact steps are
skipped.

The workflow first posts a **`Pre-checkin`** commit status with state `pending`,
then updates it to `success` or `failure` when the run finishes, so the pull
request Checks view shows the run while it is in progress. It also creates a
`Pre-checkin (details)` check run linked to the same Actions run.

The `main` ruleset requires the `Pre-checkin` status on the latest commit, so a
new push invalidates the previous run and blocks merging until Pre-checkin
passes again on the new commit. The workflow does not re-run automatically;
comment `precheckin` again or run the script.

From a branch:

```bash
# Trigger and wait for the current branch
bash ./precheckin.sh

# Push the branch first, then trigger and wait
bash ./precheckin.sh --push

# Also create and upload the release tarball
bash ./precheckin.sh --package

# Reserved options are accepted
bash ./precheckin.sh --skip-test --docs-only
```

The workflow uses the same toolchain action and `scripts/package_release.sh`
as the release workflow, but it does not verify a release tag and does not
publish a release. The default build-only path runs the script with
`--build-only`; when `package` is enabled it uploads `dist/*.tar.gz` and
`dist/SHA256SUMS.txt` as the `beamedge-server-precheck` artifact.

The toolchain install/cache steps live in
[`.github/actions/install-aarch64-toolchain`](../.github/actions/install-aarch64-toolchain)
and are shared by both workflows. If a merge queue is enabled later, the
workflow also needs a `merge_group` trigger and an automatic dispatch path.

## 5. Shared Steps and Differences

Shared scripts:

```text
scripts/build/build_server.sh
scripts/prepare/create_run_dir.sh
scripts/prepare/copy_board_scripts.sh
scripts/verify_release.sh
```

| Item | Local `build.sh` | GitHub workflow |
| :--- | :--- | :--- |
| XDMA module | Compiled by `build_xdma.sh` | Prebuilt `.github/prebuilt/xdma.ko` |
| Build directory | `build/` | `build-release/` |
| Compiler | Linaro 7.5.0 (toolchain file default) | ARM GNU 8.3 (environment override) |
| C++ runtime | Dynamic libstdc++ | Static libstdc++/libgcc |
| `beamedge/` output | `<repo>/beamedge/` | `build-release/staging/beamedge/` |
| VMware share copy | Enabled when mounted | Disabled with `--no-share` |
| Final output | `build/` + `beamedge/` | `dist/*.tar.gz` + `SHA256SUMS.txt` |

## 6. Runtime Compatibility Notes

The local and CI binaries are not byte-identical because they use different
compilers and link modes:

- The previously deployed server binary required only `GLIBC_2.17` and
  `GLIBCXX_3.4.22`.
- CI statically links libstdc++/libgcc, so the server no longer depends on the
  board's libstdc++ version. The bundled `librknnrt.so` still requires the
  board to provide a compatible `libstdc++` (the old server already proved it
  does).
- The remaining compatibility question is the glibc symbol version required by
  the CI binary. Check it in the development VM:

```bash
aarch64-linux-gnu-readelf -V build-release/server \
    | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1
```

and compare it with the board:

```bash
getconf GNU_LIBC_VERSION
```

If the board version is lower than the binary requirement, rebuild with a
toolchain matching the board rootfs or use the locally built package.

## 7. Quick Reference

```bash
# Local: kernel module + server + fpga_tool + beamedge/
sudo bash ./build.sh --all

# Local: server + fpga_tool only
sudo bash ./build.sh --server

# Reproduce the CI release package locally (uses the prebuilt module)
bash ./scripts/package_release.sh

# Verify release preconditions
bash ./scripts/verify_release.sh v1.0.0

# Tag and push to trigger the release workflow
bash ./release.sh v1.0.0
```
