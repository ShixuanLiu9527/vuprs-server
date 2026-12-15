# Prebuilt XDMA kernel module

`xdma.ko` is the precompiled aarch64 XDMA driver used by
`scripts/package_release.sh` and the GitHub release workflow. The workflow
deliberately does not compile kernel modules; it copies this file into
`beamedge/xdma.ko`.

The local root `build.sh` still compiles the module from `pcie/xdma` against
the configured target kernel tree and writes it to `build/xdma/xdma.ko`.

## Binary details

| Field | Value |
| :--- | :--- |
| Architecture | ARM aarch64, ELF 64-bit relocatable |
| Kernel vermagic | `4.19.232 SMP mod_unload aarch64` |
| Source | `pcie/xdma` |
| SHA-256 | `330e85c7f78fc0f00f350c8d6de283337e3a29cfa98e674493592e5ba42f5581` |

The module must match the kernel running on the board. Loading a module built
for a different kernel version fails with an `invalid module format` error.

## Updating

Rebuild the module in the local development VM:

```bash
sudo bash ./build.sh --xdma
sha256sum build/xdma/xdma.ko
```

Copy `build/xdma/xdma.ko` to `.github/prebuilt/xdma.ko`, update the table
above, and commit the new binary together with the release change. The release
check verifies that this file exists and that it is an aarch64 module.
