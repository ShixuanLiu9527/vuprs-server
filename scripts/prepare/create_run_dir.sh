#!/bin/bash

RED='\033[1;31m'
GREEN='\033[1;32m'
BLUE='\033[1;34m'
YELLOW='\033[1;33m'
NC='\033[0m'  # No Color

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
VUPRS_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
BUILD_OUTPUT="${VUPRS_ROOT}/build"
RUNTIME_SCRIPTS_DIR="${VUPRS_ROOT}/scripts/runtime"
OUTPUT_DIR="${VUPRS_ROOT}/vuprs"
XDMA_KO_OVERRIDE=""
VERSION_OVERRIDE=""
DEPLOY_SHARE=1

usage()
{
    cat <<EOF
Usage: $0 [options]

Generate the vuprs/ runtime directory from build outputs.

Options:
  --build-dir DIR   Build directory (default: <repo>/build)
  --xdma-ko FILE    XDMA module to package (default: <build-dir>/xdma/xdma.ko)
  --output DIR      Runtime directory (default: <repo>/vuprs)
  --version VERSION Release version written to version.json (default: CMakeLists.txt)
  --no-share        Do not deploy to the VMware shared folder
  -h, --help        Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir)
            [ $# -ge 2 ] || { echo "Missing value for --build-dir" >&2; exit 2; }
            BUILD_OUTPUT="$2"
            shift 2
            ;;
        --xdma-ko)
            [ $# -ge 2 ] || { echo "Missing value for --xdma-ko" >&2; exit 2; }
            XDMA_KO_OVERRIDE="$2"
            shift 2
            ;;
        --output)
            [ $# -ge 2 ] || { echo "Missing value for --output" >&2; exit 2; }
            OUTPUT_DIR="$2"
            shift 2
            ;;
        --version)
            [ $# -ge 2 ] || { echo "Missing value for --version" >&2; exit 2; }
            VERSION_OVERRIDE="$2"
            shift 2
            ;;
        --no-share)
            DEPLOY_SHARE=0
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

XDMA_DRIVER="${XDMA_KO_OVERRIDE:-${BUILD_OUTPUT}/xdma/xdma.ko}"
SERVER="${BUILD_OUTPUT}/server"
FPGA_TOOL="${BUILD_OUTPUT}/tools/fpga-cli/fpga_tool"
UPDATE_TOOL="${BUILD_OUTPUT}/vuprs-update-tool"
CONFIGS="${VUPRS_ROOT}/configs"
FFTW_OUTPUT_DIR="${BUILD_OUTPUT}/3rdparty/fftw3"
RUN_SHELL="${RUNTIME_SCRIPTS_DIR}/runtime/run_server.sh"

CMAKE_FILE="${VUPRS_ROOT}/CMakeLists.txt"
if [ -z "${VERSION_OVERRIDE}" ]; then
    VERSION_OVERRIDE="$(sed -n 's/^[[:space:]]*project[[:space:]]*([[:space:]]*vuprs[[:space:]]\+VERSION[[:space:]]\+\([0-9]\+\.[0-9]\+\.[0-9]\+\).*/\1/p' "${CMAKE_FILE}" | head -n 1)"
fi
MIN_VERSION="$(sed -n 's/^[[:space:]]*set[[:space:]]*([[:space:]]*VUPRS_MIN_VERSION[[:space:]]*"\([0-9]\+\.[0-9]\+\.[0-9]\+\)".*/\1/p' "${CMAKE_FILE}" | head -n 1)"
if ! [[ "${VERSION_OVERRIDE}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo -e "${RED}Cannot determine a valid version (got '${VERSION_OVERRIDE}').${NC}"
    exit 1
fi
if [ -z "${MIN_VERSION}" ]; then
    MIN_VERSION="${VERSION_OVERRIDE}"
fi
RKNPU2_LIB_DIR="${VUPRS_ROOT}/3rdparty/rknpu2/librknn_api/aarch64"
VM_SHARE_DIR="/mnt/hgfs/share-win"  # VMware shared folder mount point

# Check file or directories exits.

for file in "${XDMA_DRIVER}" "${SERVER}" "${FPGA_TOOL}" "${UPDATE_TOOL}" "${RUN_SHELL}" "${CONFIGS}/hardware/fpga_config.json"; do
    if [ ! -f "${file}" ]; then
        echo -e "${RED}File not found: ${file}${NC}"
        exit 1
    fi
done
for dir in "${FFTW_OUTPUT_DIR}" "${CONFIGS}" "${RKNPU2_LIB_DIR}"; do
    if [ ! -d "${dir}" ]; then
        echo -e "${RED}Dir not found: ${dir}${NC}"
        exit 1
    fi
done

# Copy file

mkdir -p "${OUTPUT_DIR}"
mkdir -p "${OUTPUT_DIR}/fftw3"
mkdir -p "${OUTPUT_DIR}/configs"
rm -f "${OUTPUT_DIR}/configs/fpga_config.json"  # legacy location; now configs/hardware/
mkdir -p "${OUTPUT_DIR}/rknpu2"
mkdir -p "${OUTPUT_DIR}/model"

cp "${XDMA_DRIVER}" "${OUTPUT_DIR}/xdma.ko"
bash "${SCRIPT_DIR}/copy_board_scripts.sh" --source "${RUNTIME_SCRIPTS_DIR}" --output "${OUTPUT_DIR}/scripts" || exit 1
mkdir -p "${OUTPUT_DIR}/scripts/update"
cp "${UPDATE_TOOL}" "${OUTPUT_DIR}/scripts/update/vuprs-update-tool"
chmod +x "${OUTPUT_DIR}/scripts/update/vuprs-update-tool"
cp "${SERVER}" "${OUTPUT_DIR}/server"
cp "${RKNPU2_LIB_DIR}"/*.so "${OUTPUT_DIR}/rknpu2/"
cp -R "${CONFIGS}/." "${OUTPUT_DIR}/configs/"
cp "${FFTW_OUTPUT_DIR}/libfftw3_threads.so" "${OUTPUT_DIR}/fftw3/"
cp "${FFTW_OUTPUT_DIR}/libfftw3_threads.so.3" "${OUTPUT_DIR}/fftw3/"
cp "${FFTW_OUTPUT_DIR}/libfftw3_threads.so.3.6.9" "${OUTPUT_DIR}/fftw3/"
cp "${FFTW_OUTPUT_DIR}/libfftw3.so" "${OUTPUT_DIR}/fftw3/"
cp "${FFTW_OUTPUT_DIR}/libfftw3.so.3" "${OUTPUT_DIR}/fftw3/"
cp "${FFTW_OUTPUT_DIR}/libfftw3.so.3.6.9" "${OUTPUT_DIR}/fftw3/"

# Release metadata consumed by the server, client and updater.
KERNEL_VERMAGIC="$(strings "${XDMA_DRIVER}" 2>/dev/null | sed -n 's/^vermagic=//p' | head -n 1)"
if [ -z "${KERNEL_VERMAGIC}" ] && command -v modinfo >/dev/null 2>&1; then
    KERNEL_VERMAGIC="$(modinfo -F vermagic "${XDMA_DRIVER}" 2>/dev/null || true)"
fi
if [ -z "${KERNEL_VERMAGIC}" ]; then
    KERNEL_VERMAGIC="unknown"
fi
cat > "${OUTPUT_DIR}/version.json" <<EOF
{
    "name": "vuprs-server",
    "version": "${VERSION_OVERRIDE}",
    "min_version": "${MIN_VERSION}",
    "arch": "aarch64",
    "protocol_version": 1,
    "kernel_vermagic": "${KERNEL_VERMAGIC}"
}
EOF

# Deploy vuprs/ and fpga_tool to the VMware shared folder (if mounted).
if [ "${DEPLOY_SHARE}" -eq 0 ]; then
    echo -e "${BLUE}Skip deploy to VMware shared folder (--no-share).${NC}"
elif mountpoint -q "${VM_SHARE_DIR}"; then
    # fpga_tool sits next to vuprs/ in the shared folder.
    if mkdir -p "${VM_SHARE_DIR}/vuprs" \
        && cp -rf "${OUTPUT_DIR}/." "${VM_SHARE_DIR}/vuprs/" \
        && cp "${FPGA_TOOL}" "${VM_SHARE_DIR}/fpga_tool"; then
        echo -e "${GREEN}Deploy to VMware shared folder DONE: ${VM_SHARE_DIR}${NC}"
    else
        echo -e "${RED}Deploy to VMware shared folder FAILED: ${VM_SHARE_DIR}${NC}"
        exit 1
    fi
else
    echo -e "${YELLOW}Warning: ${VM_SHARE_DIR} is not mounted, skip deploy to VMware shared folder.${NC}"
fi

echo -e "${GREEN}Generate DONE${NC}"
echo -e "${GREEN}You can find vuprs in ${OUTPUT_DIR}${NC}"
echo -e "${BLUE}Note: Before running, you need to place the *.rknn in the directory: vuprs/model ${NC}"
