#!/usr/bin/env bash
# Run the Pre-checkin GitHub workflow for the current branch and wait.
#
# The workflow (.github/workflows/precheckin.yml) builds and packages the
# server with the release scripts but does not publish a release. It runs
# automatically for pull requests to main; this script finds the latest run
# for HEAD, optionally pushes the branch, and waits for the result.
#
# Usage:
#   scripts/precheckin.sh [--branch BRANCH] [--push]
#
# Environment:
#   GH_TOKEN   Passed through to gh for non-interactive authentication.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "${ROOT_DIR}"

WORKFLOW="precheckin.yml"
BRANCH="$(git rev-parse --abbrev-ref HEAD)"
PUSH=0

usage()
{
    cat <<EOF
Usage: $0 [--branch BRANCH] [--push]

Wait for the Pre-checkin workflow run for the current commit.
  --branch BRANCH  Branch to check (default: the current branch)
  --push           Push the branch to origin before waiting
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

LOCAL_SHA="$(git rev-parse HEAD)"
REMOTE_SHA="$(git ls-remote origin "refs/heads/${BRANCH}" | awk '{print $1}')"
if [ -z "${REMOTE_SHA}" ]; then
    fail "Branch ${BRANCH} does not exist on origin. Push it first or pass --push."
fi
if [ "${REMOTE_SHA}" != "${LOCAL_SHA}" ]; then
    fail "origin/${BRANCH} is at ${REMOTE_SHA}, local HEAD is ${LOCAL_SHA}. Push first or pass --push."
fi

PR_NUMBER="$(gh pr view "${BRANCH}" --json number --jq '.number' 2>/dev/null || true)"
if [ -z "${PR_NUMBER}" ]; then
    fail "No pull request found for ${BRANCH}. Open a PR to run the Pre-checkin workflow."
fi

find_run()
{
    gh run list \
        --workflow "${WORKFLOW}" \
        --branch "${BRANCH}" \
        --limit 30 \
        --json databaseId,headSha,url \
        --jq ".[] | select(.headSha == \"${LOCAL_SHA}\") | [.databaseId, .url] | @tsv" \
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

RUN_LINE="$(wait_for_run 12 || true)"
if [ -z "${RUN_LINE}" ]; then
    echo "No Pre-checkin run found for ${LOCAL_SHA}; requesting one..."
    if ! gh workflow run "${WORKFLOW}" --ref "${BRANCH}"; then
        fail "Could not dispatch ${WORKFLOW}. Push the branch to trigger the pull_request run."
    fi
    RUN_LINE="$(wait_for_run 24 || true)"
fi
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
