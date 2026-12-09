#!/usr/bin/env bash
# Tag the current main branch and push the tag to trigger the GitHub release.
#
# The script checks that the current branch is main and clean, updates it with
# git pull --rebase, then creates an annotated vX.Y.Z tag and pushes only that
# tag. Pushing the tag starts .github/workflows/server-release.yml, which
# builds the aarch64 package and publishes the GitHub release.
#
# The tag must match the project version in CMakeLists.txt and the file
# docs/releases/<tag>.md must exist, otherwise the workflow would fail. Those
# preconditions are checked by scripts/verify_release.sh, the same script the
# workflow runs, before the tag is created.
#
# By default an existing tag is never moved. Use --force to delete an existing
# local and/or remote tag and recreate it for the same version.
#
# Usage:
#   scripts/release.sh v1.0.0
#   scripts/release.sh v1.0.0 --force
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "${ROOT_DIR}"

TAG=""
FORCE=0

usage()
{
    cat <<EOF
Usage: $0 TAG [--force]

Create and push an annotated release tag TAG (for example v1.0.0).
  --force    Overwrite an existing local/remote tag and its GitHub release
  -h, --help Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --force)
            FORCE=1
            shift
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
            if [ -n "${TAG}" ]; then
                echo "Unexpected argument: $1" >&2
                usage >&2
                exit 2
            fi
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
    usage >&2
    exit 2
fi
if ! [[ "${TAG}" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    fail "Invalid tag '${TAG}'. Expected the form v<major>.<minor>.<patch>, for example v1.0.0."
fi
VERSION="${TAG#v}"

# 1. Require the main branch, a clean tree, and update it.
BRANCH="$(git rev-parse --abbrev-ref HEAD)"
if [ "${BRANCH}" != "main" ]; then
    fail "Current branch is '${BRANCH}'. Switch to main before releasing."
fi
if [ -n "$(git status --porcelain)" ]; then
    fail "The working tree has uncommitted changes. Commit or stash them before releasing."
fi

echo "Updating main with git pull --rebase..."
if ! git pull --rebase; then
    fail "git pull --rebase failed. Resolve the problem and run the script again."
fi

# 2. Run the same repository checks as the GitHub release workflow.
echo "Verifying release prerequisites for ${TAG}..."
if ! bash "${SCRIPT_DIR}/verify_release.sh" --tag "${TAG}"; then
    fail "Release check failed."
fi

# 3. Create and push the tag. Existing tags are only moved with --force.
LOCAL_EXISTS=0
REMOTE_EXISTS=0
if git rev-parse --quiet --verify "refs/tags/${TAG}" >/dev/null 2>&1; then
    LOCAL_EXISTS=1
fi
REMOTE_TAG="$(git ls-remote --tags origin "refs/tags/${TAG}")" || fail "Unable to query tags on origin."
if [ -n "${REMOTE_TAG}" ]; then
    REMOTE_EXISTS=1
fi

if [ "${LOCAL_EXISTS}" -eq 1 ] || [ "${REMOTE_EXISTS}" -eq 1 ]; then
    if [ "${FORCE}" -ne 1 ]; then
        fail "Tag ${TAG} already exists. Published tags must not be moved; choose a new version or pass --force to overwrite it."
    fi
    echo "Overwriting existing tag ${TAG} (--force)..."
    if [ "${LOCAL_EXISTS}" -eq 1 ]; then
        git tag -d "${TAG}" >/dev/null || fail "Failed to delete local tag ${TAG}."
    fi
    if [ "${REMOTE_EXISTS}" -eq 1 ]; then
        git push origin ":refs/tags/${TAG}" || fail "Failed to delete remote tag ${TAG}. The remote tag was left unchanged."
    fi
fi

echo "Creating annotated tag ${TAG}..."
git tag -a "${TAG}" -m "VUPRS Server ${VERSION}" || fail "Failed to create tag ${TAG}."

echo "Pushing tag ${TAG} to origin..."
if ! git push origin "${TAG}"; then
    git tag -d "${TAG}" >/dev/null
    fail "Failed to push tag ${TAG}. The local tag was deleted; run the script again after fixing the problem."
fi

echo ""
echo "Pushed ${TAG}. GitHub Actions will build and publish the release."
echo "Open the repository's Actions tab to monitor the workflow."
