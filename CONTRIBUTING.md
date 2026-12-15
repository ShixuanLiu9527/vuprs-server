# Contributing

BeamEdge Server is developed on short-lived branches and merged through pull
requests targeting `main`. Normal development does not push directly to `main`.

## Before you start

- A Linux VM or host with the RK3568 aarch64 cross toolchain configured in
  `cmake/rk3568_toolchain.cmake`
- CMake, Git and a POSIX shell (Git Bash is sufficient for the repository
  scripts on Windows)
- GitHub CLI (`gh`) for Pre-checkin and pull-request commands
- Access to the target kernel tree only if you need to rebuild the XDMA module

Set `XDMA_ARCH`, `XDMA_CROSS_COMPILE` and `XDMA_KERNEL_DIR` in `build.sh`, then
build from the repository root:

```bash
sudo bash ./build.sh --all       # XDMA driver + server + FPGA tool
sudo bash ./build.sh --server    # server + FPGA tool only
```

CI and release packaging use the prebuilt `.github/prebuilt/xdma.ko`; only the
local `build.sh` compiles the kernel module. See
[docs/build_pipeline.md](docs/build_pipeline.md) for the full build and release
pipeline, or [docs/build_pipeline_cn.md](docs/build_pipeline_cn.md) for the
Chinese guide.

## Pull requests

1. Create a branch from `main`:

   ```bash
   git switch main
   git pull --rebase
   git switch -c <type>/<short-name>
   ```

2. Keep each pull request focused. Update tests and documentation when behavior
   or deployment steps change.
3. Push the branch and open a pull request against `main`.
4. Trigger Pre-checkin for the latest commit:
   - comment `precheckin` on the pull request, or
   - run `./precheckin.sh` from the branch.
5. Wait for the `Pre-checkin` check to pass before merging.

Pre-checkin runs on demand and builds without packaging by default. Add
`--package` only when you need to verify the release tarball. Every new commit
invalidates the previous result, so run it again after any push. The
`main-precheckin` ruleset blocks merging until the latest commit has a
successful `Pre-checkin` status.

## Commit and repository hygiene

- Use short, imperative commit subjects such as `fix: ...`, `docs: ...` or
  `ci: ...`.
- Do not commit generated build output (`build/`, `build-release/`, `dist/`,
  `beamedge/`) or local toolchain files.
- Releases are created by maintainers with `./release.sh`; normal pull requests
  never publish a release.
