# GitHub automation

This directory contains repository automation and does not contain application
code.

- `workflows/server-release.yml` - builds the aarch64 server and FPGA tool for
  `v*` tags, packages the runtime directory as
  `BeamEdge-Server-<version>-aarch64.tar.gz`, generates `SHA256SUMS.txt`, and
  publishes the files as a GitHub Release.
- `workflows/precheckin.yml` - builds the server on demand without publishing
  a release. It is triggered by `precheckin.sh`, by `precheckin-command.yml`,
  or manually from the Actions tab; packaging is opt-in. It reports a pending
  `Pre-checkin` status while running, the final status required by the `main`
  ruleset, and a `Pre-checkin (details)` check run linked to the run.
- `workflows/precheckin-command.yml` - dispatches Pre-checkin when an
  authorized user comments `precheckin` on a pull request.
- `actions/install-aarch64-toolchain/` - shared cache and installation steps
  for the ARM GNU 8.3 aarch64 cross toolchain.

The release workflow does **not** compile the XDMA kernel module. It copies the
prebuilt module from `.github/prebuilt/xdma.ko` into `beamedge/`. The local root
`build.sh` remains the only flow that compiles the module against the target
kernel tree.

See [the build pipeline guide](../docs/build_pipeline.md) for the local build,
release trigger, prerequisites and asset list.
