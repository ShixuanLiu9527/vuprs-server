#!/usr/bin/env bash
# Copy the board-side runtime scripts into an output directory.
#
# Used by the root build.sh to populate build/scripts/ and by
# create_run_dir.sh to populate the vuprs/ runtime directory, so the list of
# board scripts is defined in one place.
#
# Usage:
#   scripts/prepare/copy_board_scripts.sh [--source DIR] [--output DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

SOURCE_DIR="${ROOT_DIR}/scripts/runtime"
OUTPUT_DIR="${ROOT_DIR}/build/scripts"

BOARD_SCRIPTS=(
    net_config.sh
    setup_dhcp.sh
    install_server_service.sh
    setup_all.sh
    mount_xdma.sh
    run_server.sh
)

usage()
{
    cat <<EOF
Usage: $0 [--source DIR] [--output DIR]

Copy the board-side scripts from SOURCE_DIR (default: <repo>/scripts/runtime)
into OUTPUT_DIR (default: <repo>/build/scripts) and mark them executable.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --source)
            [ $# -ge 2 ] || { echo "Missing value for --source" >&2; exit 2; }
            SOURCE_DIR="$2"
            shift 2
            ;;
        --output)
            [ $# -ge 2 ] || { echo "Missing value for --output" >&2; exit 2; }
            OUTPUT_DIR="$2"
            shift 2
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

if [ ! -d "${SOURCE_DIR}" ]; then
    echo "ERROR: source directory not found: ${SOURCE_DIR}" >&2
    exit 1
fi

mkdir -p "${OUTPUT_DIR}"
for script in "${BOARD_SCRIPTS[@]}"; do
    if [ ! -f "${SOURCE_DIR}/${script}" ]; then
        echo "ERROR: board script not found: ${SOURCE_DIR}/${script}" >&2
        exit 1
    fi
    cp -f "${SOURCE_DIR}/${script}" "${OUTPUT_DIR}/${script}"
    chmod +x "${OUTPUT_DIR}/${script}"
done

echo "Copied board scripts to ${OUTPUT_DIR}"
