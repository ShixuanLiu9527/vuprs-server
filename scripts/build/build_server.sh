#!/usr/bin/env bash
# Build the BeamEdge server and FPGA tool with the aarch64 cross toolchain.
#
# This is the shared build step used by the local root build.sh and by
# scripts/package_release.sh (and therefore the GitHub release workflow), so
# both paths configure and compile the same CMake targets.
#
# The XDMA kernel module is NOT built here. It is built only by the local
# root build.sh, which has access to the target kernel tree.
#
# Environment variables:
#   BUILD_DIR               CMake build directory (default: <repo>/build)
#   BUILD_TYPE              Optional CMake build type. When unset, the build
#                           keeps the local default (no CMAKE_BUILD_TYPE), so
#                           existing local outputs are unchanged.
#   JOBS                    Parallel build jobs (default: nproc)
#   CMAKE_TOOLCHAIN_FILE    Toolchain file (default: cmake/rk3568_toolchain.cmake)
#   BEAMEDGE_EXE_LINKER_FLAGS  Extra executable linker flags. The release build
#                           sets -static-libstdc++ -static-libgcc here.
#   BEAMEDGE_CXX_STANDARD_LIBRARIES
#                           Extra C++ standard libraries appended to the link
#                           line. The release workflow sets -lstdc++fs for the
#                           GCC 8 toolchain (std::filesystem support).
#
# Usage:
#   scripts/build/build_server.sh [--clean]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
CMAKE_TOOLCHAIN_FILE="${CMAKE_TOOLCHAIN_FILE:-${ROOT_DIR}/cmake/rk3568_toolchain.cmake}"

usage()
{
    cat <<EOF
Usage: $0 [--clean]

Configure and build the server and FPGA tool. --clean removes the build
directory and exits without building.
EOF
}

CLEAN_ONLY=0
while [ $# -gt 0 ]; do
    case "$1" in
        --clean)
            CLEAN_ONLY=1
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

if [ "${CLEAN_ONLY}" -eq 1 ]; then
    if [ -z "${BUILD_DIR}" ] || [ "${BUILD_DIR}" = "/" ] || [ "${BUILD_DIR}" = "${ROOT_DIR}" ]; then
        echo "ERROR: unsafe build directory: '${BUILD_DIR}'" >&2
        exit 1
    fi
    rm -rf -- "${BUILD_DIR}"
    echo "Cleaned ${BUILD_DIR}"
    exit 0
fi

if [[ ! -f "${CMAKE_TOOLCHAIN_FILE}" ]]; then
    echo "ERROR: toolchain file not found: ${CMAKE_TOOLCHAIN_FILE}" >&2
    exit 1
fi

CMAKE_ARGS=()
if [[ -n "${BUILD_TYPE:-}" ]]; then
    CMAKE_ARGS+=("-DCMAKE_BUILD_TYPE=${BUILD_TYPE}")
fi
if [[ -n "${BEAMEDGE_EXE_LINKER_FLAGS:-}" ]]; then
    CMAKE_ARGS+=("-DCMAKE_EXE_LINKER_FLAGS=${BEAMEDGE_EXE_LINKER_FLAGS}")
fi
if [[ -n "${BEAMEDGE_CXX_STANDARD_LIBRARIES:-}" ]]; then
    CMAKE_ARGS+=("-DCMAKE_CXX_STANDARD_LIBRARIES=${BEAMEDGE_CXX_STANDARD_LIBRARIES}")
fi

mkdir -p "${BUILD_DIR}"

echo "Configuring BeamEdge server and FPGA tool..."
echo "  build dir: ${BUILD_DIR}"
echo "  toolchain: ${CMAKE_TOOLCHAIN_FILE}"
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${CMAKE_TOOLCHAIN_FILE}" \
    ${CMAKE_ARGS[@]+"${CMAKE_ARGS[@]}"}

echo "Building BeamEdge server and FPGA tool (${JOBS} jobs)..."
cmake --build "${BUILD_DIR}" --parallel "${JOBS}"

for artifact in "${BUILD_DIR}/server" "${BUILD_DIR}/tools/fpga-cli/fpga_tool" "${BUILD_DIR}/beamedge-update-tool"; do
    if [[ ! -f "${artifact}" ]]; then
        echo "ERROR: expected build artifact not found: ${artifact}" >&2
        exit 1
    fi
done

echo "Build server and FPGA tool DONE."
