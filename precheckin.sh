#!/usr/bin/env bash
# Trigger the Pre-checkin GitHub workflow for a branch and wait.
#
# The workflow (.github/workflows/precheckin.yml) builds the server with the
# release scripts but does not publish a release; packaging is optional. It
# runs only on demand: a `precheckin` pull-request comment, the Actions "Run
# workflow" button, or this script.
#
# Usage:
#   ./precheckin.sh [--branch BRANCH] [--push] [--skip-test] [--package] [--docs-only]
#
# Environment:
#   GH_TOKEN   Passed through to gh for non-interactive authentication.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="${SCRIPT_DIR}"
cd "${ROOT_DIR}"

WORKFLOW="precheckin.yml"
BRANCH="$(git rev-parse --abbrev-ref HEAD)"
PUSH=0
SKIP_TEST=false
PACKAGE=false
DOCS_ONLY=false

usage()
{
    cat <<EOF
Usage: $0 [--branch BRANCH] [--push] [--skip-test] [--package] [--docs-only]

Trigger the Pre-checkin workflow for the current commit and wait for it.
  --branch BRANCH  Branch to check (default: the current branch)
  --push           Push the branch to origin before triggering
  --skip-test      Reserved for future use (accepted and passed through)
  --package        Also create the release tarball and upload it
  --docs-only      Skip the build; pass only when the diff against main is docs/ only
  -h, --help       Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --branch)
            [ $# -ge 2 ] || { echo "Missing value for --branch" >&2; exit 2; }
            BRANCH="$2"
            shift 2
            ;;
        --push)
            PUSH=1
            shift
            ;;
        --skip-test)
            SKIP_TEST=true
            shift
            ;;
        --package)
            PACKAGE=true
            shift
            ;;
        --docs-only)
            DOCS_ONLY=true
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

fail()
{
    echo "ERROR: $*" >&2
    exit 1
}

if [ "${BRANCH}" = "HEAD" ]; then
    fail "Detached HEAD; pass --branch BRANCH."
fi
if ! command -v gh >/dev/null 2>&1; then
    fail "GitHub CLI (gh) is not installed."
fi
if ! gh auth status >/dev/null 2>&1; then
    fail "gh is not authenticated. Run 'gh auth login' or set GH_TOKEN."
fi

if [ "${PUSH}" -eq 1 ]; then
    echo "Pushing ${BRANCH}..."
    git push origin "${BRANCH}" || fail "Failed to push ${BRANCH}."
fi

LOCAL_SHA="$(git rev-parse "refs/heads/${BRANCH}" 2>/dev/null || true)"
if [ -z "${LOCAL_SHA}" ]; then
    fail "Local branch not found: ${BRANCH}."
fi

REMOTE_SHA="$(git ls-remote origin "refs/heads/${BRANCH}" | awk '{print $1}')"
if [ -z "${REMOTE_SHA}" ]; then
    fail "Branch ${BRANCH} does not exist on origin. Push it first or pass --push."
fi
if [ "${REMOTE_SHA}" != "${LOCAL_SHA}" ]; then
    fail "origin/${BRANCH} is at ${REMOTE_SHA}, local branch is at ${LOCAL_SHA}. Push first or pass --push."
fi

if [ -n "$(git status --porcelain)" ] && [ "${BRANCH}" = "$(git rev-parse --abbrev-ref HEAD)" ]; then
    echo "WARNING: the working tree has uncommitted changes; the workflow uses the pushed commit." >&2
fi

REPO="$(gh repo view --json nameWithOwner --jq '.nameWithOwner')" || fail "Cannot determine the GitHub repository."
BEFORE_ID="$(gh run list --workflow "${WORKFLOW}" --branch "${BRANCH}" --limit 1 \
    --json databaseId --jq '.[0].databaseId // 0' 2>/dev/null || echo 0)"

echo "Requesting Pre-checkin for ${LOCAL_SHA}..."
if ! gh workflow run "${WORKFLOW}" \
    --repo "${REPO}" \
    --ref "${BRANCH}" \
    -F skip_test="${SKIP_TEST}" \
    -F package="${PACKAGE}" \
    -F docs_only="${DOCS_ONLY}"; then
    fail "Could not dispatch ${WORKFLOW}. Is the workflow present on the default branch?"
fi

find_run()
{
    gh run list \
        --workflow "${WORKFLOW}" \
        --branch "${BRANCH}" \
        --limit 30 \
        --json databaseId,headSha,url \
        --jq ".[] | select(.headSha == \"${LOCAL_SHA}\" and .databaseId > ${BEFORE_ID}) | [.databaseId, .url] | @tsv" \
        | head -n 1
}

wait_for_run()
{
    local attempts="$1"
    local i line
    for ((i = 0; i < attempts; i++)); do
        line="$(find_run || true)"
        if [ -n "${line}" ]; then
            printf '%s\n' "${line}"
            return 0
        fi
        sleep 5
    done
    return 1
}

RUN_LINE="$(wait_for_run 24 || true)"
if [ -z "${RUN_LINE}" ]; then
    fail "Timed out waiting for the Pre-checkin run."
fi

IFS=$'\t' read -r RUN_ID RUN_URL <<< "${RUN_LINE}"
echo "Pre-checkin run: ${RUN_URL}"
if gh run watch "${RUN_ID}" --interval 20 --exit-status; then
    echo "Pre-checkin passed."
else
    fail "Pre-checkin failed. See ${RUN_URL}"
fi
