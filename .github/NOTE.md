# GitHub automation

This directory contains repository automation and does not contain application
code.

- `workflows/server-release.yml` - builds the aarch64 server and FPGA tool for
  `v*` tags, packages the runtime directory as
  `VUPRS-Server-<version>-aarch64.tar.gz`, generates `SHA256SUMS.txt`, and
  publishes the files as a GitHub Release.

The workflow does **not** compile the XDMA kernel module. It copies the
prebuilt module from `.github/prebuilt/xdma.ko` into `vuprs/`. The local root
`build.sh` remains the only flow that compiles the module against the target
kernel tree.

See [the build and usage guide](../docs/build_and_usage.md#12-automated-github-release)
for the release trigger, prerequisites and asset list.
