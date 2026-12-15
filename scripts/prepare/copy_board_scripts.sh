#!/usr/bin/env bash
# Copy the board-side runtime scripts tree into an output directory.
#
# Used by the root build.sh to populate build/scripts/ and by
# create_run_dir.sh to populate beamedge/scripts/, so the board script layout is
# defined in one place.
#
# Usage:
#   scripts/prepare/copy_board_scripts.sh [--source DIR] [--output DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

SOURCE_DIR="${ROOT_DIR}/scripts/runtime"
OUTPUT_DIR="${ROOT_DIR}/build/scripts"

usage()
{
    cat <<EOF
Usage: $0 [--source DIR] [--output DIR]

Copy the board-side scripts tree from SOURCE_DIR (default: <repo>/scripts/runtime)
into OUTPUT_DIR (default: <repo>/build/scripts), preserving its directory layout
and marking shell scripts executable.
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

if [ -z "${OUTPUT_DIR}" ] || [ "${OUTPUT_DIR}" = "/" ] || [ "${OUTPUT_DIR}" = "${ROOT_DIR}" ]; then
    echo "ERROR: unsafe output directory: '${OUTPUT_DIR}'" >&2
    exit 1
fi

rm -rf -- "${OUTPUT_DIR}"
mkdir -p "${OUTPUT_DIR}"
cp -R "${SOURCE_DIR}/." "${OUTPUT_DIR}/"
find "${OUTPUT_DIR}" -type f -name '*.sh' -exec chmod +x {} +

echo "Copied board scripts to ${OUTPUT_DIR}"
