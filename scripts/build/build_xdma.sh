#!/usr/bin/env bash
# Build or clean the XDMA kernel module against the target kernel tree.
#
# This step is local to the development VM: it needs the target kernel source
# tree and cross toolchain. The GitHub release workflow never runs it and uses
# the prebuilt module in .github/prebuilt/xdma.ko instead.
#
# Environment variables:
#   XDMA_ARCH           Kernel ARCH (default: arm64)
#   XDMA_CROSS_COMPILE  Cross compiler prefix (default: empty, native build)
#   XDMA_KERNEL_DIR     Target kernel source/build tree (required)
#   XDMA_SOURCE_DIR     Driver source directory (default: <repo>/pcie/xdma)
#   XDMA_OUTPUT_DIR     Artifact directory (default: <repo>/build/xdma)
#
# Usage:
#   scripts/build/build_xdma.sh [--build|--clean]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

XDMA_ARCH="${XDMA_ARCH:-arm64}"
XDMA_CROSS_COMPILE="${XDMA_CROSS_COMPILE:-}"
XDMA_KERNEL_DIR="${XDMA_KERNEL_DIR:-}"
XDMA_SOURCE_DIR="${XDMA_SOURCE_DIR:-${ROOT_DIR}/pcie/xdma}"
XDMA_OUTPUT_DIR="${XDMA_OUTPUT_DIR:-${ROOT_DIR}/build/xdma}"

usage()
{
    cat <<EOF
Usage: $0 [--build|--clean]

Build or clean the XDMA kernel module (default: --build). Configuration is
read from the environment: XDMA_ARCH, XDMA_CROSS_COMPILE, XDMA_KERNEL_DIR,
XDMA_SOURCE_DIR and XDMA_OUTPUT_DIR.
EOF
}

ACTION="build"
while [ $# -gt 0 ]; do
    case "$1" in
        --build)
            ACTION="build"
            shift
            ;;
        --clean)
            ACTION="clean"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [ ! -d "${XDMA_SOURCE_DIR}" ]; then
    echo "ERROR: XDMA source directory not found: ${XDMA_SOURCE_DIR}" >&2
    exit 1
fi
if [ -z "${XDMA_KERNEL_DIR}" ]; then
    echo "ERROR: XDMA_KERNEL_DIR is not set." >&2
    exit 1
fi

echo ""
echo "XDMA driver setting:"
echo "  ARCH: ${XDMA_ARCH}"
echo "  CROSS_COMPILE: ${XDMA_CROSS_COMPILE}"
echo "  Kernel dir: ${XDMA_KERNEL_DIR}"
echo ""

cd "${XDMA_SOURCE_DIR}"

case "${ACTION}" in
    build)
        echo "Build XDMA Driver..."
        echo "Make all..."
        make all ARCH="${XDMA_ARCH}" CROSS_COMPILE="${XDMA_CROSS_COMPILE}" BUILDSYSTEM_DIR="${XDMA_KERNEL_DIR}"

        if [ ! -f "${XDMA_SOURCE_DIR}/xdma.ko" ]; then
            echo "ERROR: file not found: ${XDMA_SOURCE_DIR}/xdma.ko" >&2
            echo "Build XDMA Driver FAILED" >&2
            exit 1
        fi

        # Keep the source directory clean by moving all build outputs into
        # build/xdma/.
        mkdir -p "${XDMA_OUTPUT_DIR}"
        mv -f xdma.ko "${XDMA_OUTPUT_DIR}/xdma.ko"
        mv -f *.o *.mod *.mod.c *.mod.o .*.cmd modules.order Module.symvers "${XDMA_OUTPUT_DIR}/" 2>/dev/null || true
        rm -rf "${XDMA_OUTPUT_DIR}/.tmp_versions"
        mv -f .tmp_versions "${XDMA_OUTPUT_DIR}/" 2>/dev/null || true
        echo "Build XDMA Driver DONE"
        ;;

    clean)
        echo "Clean XDMA Driver..."
        CLEAN_STATUS=0
        make clean ARCH="${XDMA_ARCH}" CROSS_COMPILE="${XDMA_CROSS_COMPILE}" BUILDSYSTEM_DIR="${XDMA_KERNEL_DIR}" || CLEAN_STATUS=$?
        rm -rf "${XDMA_OUTPUT_DIR}"
        if [ "${CLEAN_STATUS}" -ne 0 ]; then
            echo "WARNING: make clean failed (exit ${CLEAN_STATUS}); removed ${XDMA_OUTPUT_DIR} anyway." >&2
            echo "Clean XDMA Driver FAILED" >&2
        else
            echo "Clean XDMA Driver DONE"
        fi
        exit "${CLEAN_STATUS}"
        ;;
esac
