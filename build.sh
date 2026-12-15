#!/bin/bash
# Local development VM entry point.
#
# This script only orchestrates the shared scripts under scripts/:
#   build/build_xdma.sh           XDMA kernel module (local only; CI uses the
#                                 prebuilt module in .github/prebuilt/)
#   build/build_server.sh         server + FPGA tool (also used by the release
#                                 flow)
#   prepare/copy_board_scripts.sh board scripts copied to build/scripts/
#   prepare/create_run_dir.sh     beamedge/ runtime directory
#
# The GitHub release workflow reuses build_server.sh and create_run_dir.sh
# through scripts/package_release.sh and never compiles the kernel module.

# ---------------------------------- XDMA MAKE Config --------------------------------------------

export XDMA_ARCH="arm64"
export XDMA_CROSS_COMPILE="/home/lsx/source/linux/rk356x_linux/prebuilts/gcc/linux-x86/aarch64/gcc-linaro-6.3.1-2017.05-x86_64_aarch64-linux-gnu/bin/aarch64-linux-gnu-"
export XDMA_KERNEL_DIR="/home/lsx/source/linux/rk356x_linux/kernel"

# ------------------------------------------------------------------------------------------------

RED='\033[1;31m'
GREEN='\033[1;32m'
BLUE='\033[1;34m'
NC='\033[0m'  # No Color

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"  # Current dir
BUILD_OUTPUT="${SCRIPT_DIR}/build"  # Build dir
XDMA_OUTPUT_DIR="${BUILD_OUTPUT}/xdma"
BOARD_SCRIPTS_OUTPUT="${BUILD_OUTPUT}/scripts"
export XDMA_OUTPUT_DIR

build_xdma()
{
    bash "${SCRIPT_DIR}/scripts/build/build_xdma.sh" --build || exit 1
}

build_server()
{
    echo -e "${BLUE}Build Server & Tool...${NC}"
    BUILD_DIR="${BUILD_OUTPUT}" bash "${SCRIPT_DIR}/scripts/build/build_server.sh" || exit 1
    echo -e "${GREEN}Build Server & Tool DONE${NC}"
}

copy_board_scripts()
{
    echo -e "${BLUE}Copy board scripts to ${BOARD_SCRIPTS_OUTPUT}...${NC}"
    bash "${SCRIPT_DIR}/scripts/prepare/copy_board_scripts.sh" \
        --source "${SCRIPT_DIR}/scripts/runtime" \
        --output "${BOARD_SCRIPTS_OUTPUT}" || exit 1
    echo -e "${GREEN}Copy board scripts DONE${NC}"
}

clean_xdma()
{
    echo -e "${BLUE}Cleaning XDMA Driver...${NC}"
    bash "${SCRIPT_DIR}/scripts/build/build_xdma.sh" --clean
}

clean_server()
{
    echo -e "${BLUE}Cleaning Server & Tool...${NC}"
    BUILD_DIR="${BUILD_OUTPUT}" bash "${SCRIPT_DIR}/scripts/build/build_server.sh" --clean || exit 1
}

deploy_run_dir()
{
    local RUN_DIR_SCRIPT="${SCRIPT_DIR}/scripts/prepare/create_run_dir.sh"
    # Only deploy when all build outputs exist, otherwise remind the user.
    if [ -f "${BUILD_OUTPUT}/xdma/xdma.ko" ] && [ -f "${BUILD_OUTPUT}/server" ] && [ -f "${BUILD_OUTPUT}/tools/fpga-cli/fpga_tool" ]; then
        bash "${RUN_DIR_SCRIPT}" || exit 1
    else
        echo -e "${BLUE}Note: skip generating beamedge, missing build outputs (build/xdma/xdma.ko, build/server or build/tools/fpga-cli/fpga_tool).${NC}"
    fi
}

show_help()
{
    echo ""
    echo "Usage: $0 [OPTION]"
    echo "options:"
    echo "  --all          compile XDMA Driver, Server and FPGA-Tool"
    echo "  --xdma         compile XDMA Driver"
    echo "  --server       compile Server and FPGA-Tool"
    echo "  --clean-all    clean all compiled files"
    echo "  --clean-xdma   clean XDMA Driver compiled files"
    echo "  --clean-server clean Server and FPGA-Tool compiled files"
    echo "  -h, --help     show help"
}

case "$1" in
    --all)
        build_xdma
        build_server
        deploy_run_dir
        copy_board_scripts
        echo -e "${GREEN}You can find the output in ./build${NC}"
        ;;

    --xdma)
        build_xdma
        copy_board_scripts
        echo -e "${GREEN}You can find the output in ./build${NC}"
        ;;

    --server)
        build_server
        deploy_run_dir
        copy_board_scripts
        echo -e "${GREEN}You can find the output in ./build${NC}"
        ;;

    --clean-all)
        clean_xdma
        clean_server
        echo -e "${GREEN}Clean DONE${NC}"
        ;;

    --clean-xdma)
        clean_xdma
        echo -e "${GREEN}Clean DONE${NC}"
        ;;

    --clean-server)
        clean_server
        echo -e "${GREEN}Clean DONE${NC}"
        ;;

    -h|--help|"")
        show_help
        ;;

    *)
        echo "Unknown option: $1" >&2
        show_help >&2
        exit 2
        ;;
esac

cd "${SCRIPT_DIR}"
echo ""
