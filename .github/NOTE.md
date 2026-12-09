# GitHub automation

This directory contains repository automation and does not contain application
code.

- `workflows/server-release.yml` - builds the aarch64 server and FPGA tool for
  `v*` tags, packages the runtime directory as
  `VUPRS-Server-<version>-aarch64.tar.gz`, generates `SHA256SUMS.txt`, and
  publishes the files as a GitHub Release.
- `workflows/precheckin.yml` - builds and packages every pull request to
  `main` without publishing a release. It reports the `Pre-checkin` status
  check required by the `main` ruleset and also runs on `merge_group`. Use
  `scripts/precheckin.sh` to wait for the run from the command line.
- `actions/install-aarch64-toolchain/` - shared cache and installation steps
  for the ARM GNU 8.3 aarch64 cross toolchain.

The release workflow does **not** compile the XDMA kernel module. It copies the
prebuilt module from `.github/prebuilt/xdma.ko` into `vuprs/`. The local root
`build.sh` remains the only flow that compiles the module against the target
kernel tree.

See [the build pipeline guide](../docs/build_pipeline.md) for the local build,
release trigger, prerequisites and asset list.
