#!/usr/bin/env bash
# Verify a release tag against the repository before a release is built.
#
# Checks that the tag matches the project version in CMakeLists.txt, that the
# release notes file docs/releases/<tag>.md exists, and that the prebuilt XDMA
# module used by the workflow is present.
#
# This is the same check the GitHub release workflow runs. scripts/release.sh
# calls it before pushing the tag, so the local preflight and CI cannot drift
# apart.
#
# Usage:
#   scripts/verify_release.sh v1.0.0
#   GITHUB_REF_NAME=v1.0.0 scripts/verify_release.sh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

TAG="${GITHUB_REF_NAME:-}"

usage()
{
    cat <<EOF
Usage: $0 [--tag] TAG

Verify release tag TAG (for example v1.0.0) against CMakeLists.txt, the
release notes and the prebuilt XDMA module. When TAG is omitted, the
GITHUB_REF_NAME environment variable is used.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --tag)
            [ $# -ge 2 ] || { echo "Missing value for --tag" >&2; exit 2; }
            TAG="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
        *)
            TAG="$1"
            shift
            ;;
    esac
done

fail()
{
    echo "ERROR: $*" >&2
    exit 1
}

if [ -z "${TAG}" ]; then
    fail "No tag was provided and GITHUB_REF_NAME is not set."
fi
if ! [[ "${TAG}" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    fail "Invalid tag '${TAG}'. Expected the form v<major>.<minor>.<patch>, for example v1.0.0."
fi

PROJECT_VERSION="$(sed -n 's/^[[:space:]]*project[[:space:]]*([[:space:]]*vuprs[[:space:]]\+VERSION[[:space:]]\+\([0-9]\+\.[0-9]\+\.[0-9]\+\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)"
if [ -z "${PROJECT_VERSION}" ]; then
    fail "Cannot read the project version from CMakeLists.txt."
fi
if [ "${TAG}" != "v${PROJECT_VERSION}" ]; then
    fail "Tag ${TAG} does not match project version v${PROJECT_VERSION}."
fi

NOTES="${ROOT_DIR}/docs/releases/${TAG}.md"
if [ ! -s "${NOTES}" ]; then
    fail "Missing or empty release notes: docs/releases/${TAG}.md"
fi

XDMA_KO="${ROOT_DIR}/.github/prebuilt/xdma.ko"
if [ ! -f "${XDMA_KO}" ]; then
    fail "Missing prebuilt XDMA module: .github/prebuilt/xdma.ko"
fi
if command -v file >/dev/null 2>&1; then
    if ! file "${XDMA_KO}" | grep -q "aarch64"; then
        fail ".github/prebuilt/xdma.ko is not an aarch64 kernel module."
    fi
fi

echo "Verified ${TAG} against project version v${PROJECT_VERSION}, docs/releases/${TAG}.md and .github/prebuilt/xdma.ko."
