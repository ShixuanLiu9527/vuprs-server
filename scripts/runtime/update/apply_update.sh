#!/bin/bash
# Verify and apply a VUPRS server update package.
#
# The update only replaces vuprs/server and vuprs/version.json. Configs,
# model, xdma.ko and runtime libraries are not replaced.
#
# Usage:
#   sudo bash scripts/update/apply_update.sh --verify --package FILE --sha256 HASH
#   sudo bash scripts/update/apply_update.sh --apply  --package FILE --sha256 HASH
#
# Package compatibility:
#   - SHA-256 must match
#   - arch must be aarch64
#   - kernel_vermagic must match when the installed version/vermagic is known
#   - configs except array_config.json must match the installed configs
#     (server_config.json update-token/update-port are ignored)
#   - downgrade requires target version >= installed min_version

set -u -o pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
VUPRS_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
cd "${VUPRS_ROOT}" || exit 1

STATE_FILE="${VUPRS_ROOT}/update_state.json"
STAGING_ROOT="${VUPRS_ROOT}/.update"
PID_FILE="/run/vuprs.pid"
SERVICE_NAME="vuprs-server"

ACTION=""
PACKAGE=""
EXPECTED_SHA256=""

VERIFY_CURRENT_VERSION="${VERIFY_CURRENT_VERSION:-}"
VERIFY_TARGET_VERSION="${VERIFY_TARGET_VERSION:-}"

usage()
{
    cat <<EOF
Usage: $0 --verify|--apply --package FILE --sha256 HASH

Options:
  --verify          Validate the package against the installed server
  --apply           Validate, stop the server, replace server/version.json and restart
  --package FILE    Release tarball (VUPRS-Server-<version>-aarch64.tar.gz)
  --sha256 HASH     Expected SHA-256 of the tarball
  -h, --help        Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --verify) ACTION="verify"; shift ;;
        --apply) ACTION="apply"; shift ;;
        --package)
            [ $# -ge 2 ] || { echo "Missing value for --package" >&2; exit 2; }
            PACKAGE="$2"; shift 2 ;;
        --sha256)
            [ $# -ge 2 ] || { echo "Missing value for --sha256" >&2; exit 2; }
            EXPECTED_SHA256="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

die()
{
    echo "ERROR: $*" >&2
    exit 1
}

log()
{
    echo "[update] $*"
}

trim()
{
    printf '%s' "$1" | tr '\n' ' ' | sed 's/[[:space:]]*$//'
}

write_state()
{
    local state="$1"
    local from="$2"
    local to="$3"
    local message
    message="$(printf '%s' "$4" | tr '\n' ' ' | sed 's/\\/\\\\/g; s/"/\\"/g')"
    local now
    now="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    mkdir -p "${STAGING_ROOT}" 2>/dev/null || true
    printf '{\n    "state": "%s",\n    "from_version": "%s",\n    "to_version": "%s",\n    "message": "%s",\n    "updated_at": "%s"\n}\n' \
        "${state}" "${from}" "${to}" "${message}" "${now}" > "${STATE_FILE}.tmp" || return 1
    mv -f "${STATE_FILE}.tmp" "${STATE_FILE}" || return 1
}

field_from_json()
{
    local file="$1"
    local field="$2"
    sed -n 's/.*"'"${field}"'"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "${file}" | head -n 1
}

version_lt()
{
    local a="$1" b="$2"
    local a1 a2 a3 b1 b2 b3
    IFS=. read -r a1 a2 a3 <<< "${a}"
    IFS=. read -r b1 b2 b3 <<< "${b}"
    if (( 10#${a1:-0} < 10#${b1:-0} )); then return 0; fi
    if (( 10#${a1:-0} > 10#${b1:-0} )); then return 1; fi
    if (( 10#${a2:-0} < 10#${b2:-0} )); then return 0; fi
    if (( 10#${a2:-0} > 10#${b2:-0} )); then return 1; fi
    if (( 10#${a3:-0} < 10#${b3:-0} )); then return 0; fi
    return 1
}

read_xdma_vermagic()
{
    local ko="${VUPRS_ROOT}/xdma.ko"
    if [ -f "${ko}" ] && command -v strings >/dev/null 2>&1; then
        strings "${ko}" 2>/dev/null | sed -n 's/^vermagic=//p' | head -n 1
    fi
}

verify_package()
{
    local package="$1"
    local expected_sha="$2"
    local expected_lower actual_sha
    local tmp_dir=""
    local target_version target_min_version target_arch target_vermagic
    local current_version="0.0.0" current_min_version="0.0.0"
    local current_arch="" current_vermagic=""

    [ -f "${package}" ] || die "package not found: ${package}"
    [ -n "${expected_sha}" ] || die "SHA-256 is required"
    expected_lower="$(printf '%s' "${expected_sha}" | tr 'A-F' 'a-f')"
    if ! [[ "${expected_lower}" =~ ^[0-9a-f]{64}$ ]]; then
        die "invalid SHA-256: ${expected_sha}"
    fi
    actual_sha="$(sha256sum "${package}" | awk '{print $1}')"
    if [ "${actual_sha}" != "${expected_lower}" ]; then
        die "SHA-256 mismatch: expected ${expected_lower}, got ${actual_sha}"
    fi

    local list_file="${STAGING_ROOT}/tar-list.txt"
    mkdir -p "${STAGING_ROOT}" || die "cannot create ${STAGING_ROOT}"
    tar -tzf "${package}" > "${list_file}" 2>/dev/null || { rm -f "${list_file}"; die "invalid tar.gz package"; }
    if grep -Ev '^vuprs(/|$)' "${list_file}" | grep -q .; then
        rm -f "${list_file}"
        die "package contains paths outside vuprs/"
    fi
    if grep -Eq '(^|/)\.\.(/|$)' "${list_file}"; then
        rm -f "${list_file}"
        die "package contains unsafe path"
    fi
    grep -qx 'vuprs/server' "${list_file}" || { rm -f "${list_file}"; die "package missing vuprs/server"; }
    grep -qx 'vuprs/version.json' "${list_file}" || { rm -f "${list_file}"; die "package missing vuprs/version.json"; }
    rm -f "${list_file}"

    tmp_dir="$(mktemp -d "${STAGING_ROOT}/verify.XXXXXX")" || die "cannot create temporary directory"
    if ! tar -xzf "${package}" -C "${tmp_dir}" --no-same-owner vuprs/version.json vuprs/configs 2>/dev/null; then
        rm -rf "${tmp_dir}"
        die "cannot extract version.json/configs from package"
    fi

    local target_json="${tmp_dir}/vuprs/version.json"
    [ -f "${target_json}" ] || { rm -rf "${tmp_dir}"; die "missing vuprs/version.json"; }
    target_version="$(field_from_json "${target_json}" version)"
    target_min_version="$(field_from_json "${target_json}" min_version)"
    target_arch="$(field_from_json "${target_json}" arch)"
    target_vermagic="$(field_from_json "${target_json}" kernel_vermagic)"
    if ! [[ "${target_version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
        rm -rf "${tmp_dir}"; die "invalid target version: '${target_version}'"
    fi
    if ! [[ "${target_min_version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
        rm -rf "${tmp_dir}"; die "invalid target min_version: '${target_min_version}'"
    fi
    if [ -z "${target_arch}" ]; then
        rm -rf "${tmp_dir}"; die "missing target arch"
    fi
    if [ "${target_arch}" != "aarch64" ]; then
        rm -rf "${tmp_dir}"; die "unsupported target arch: ${target_arch}"
    fi

    local current_json="${VUPRS_ROOT}/version.json"
    if [ -f "${current_json}" ]; then
        current_version="$(field_from_json "${current_json}" version)"
        current_min_version="$(field_from_json "${current_json}" min_version)"
        current_arch="$(field_from_json "${current_json}" arch)"
        current_vermagic="$(field_from_json "${current_json}" kernel_vermagic)"
        if ! [[ "${current_version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
            rm -rf "${tmp_dir}"; die "invalid installed version.json version: '${current_version}'"
        fi
        if ! [[ "${current_min_version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
            current_min_version="0.0.0"
        fi
    fi
    if [ -z "${current_arch}" ]; then
        current_arch="aarch64"
    fi
    if [ -z "${current_vermagic}" ]; then
        current_vermagic="$(read_xdma_vermagic)"
    fi

    if [ -n "${current_arch}" ] && [ "${target_arch}" != "${current_arch}" ]; then
        rm -rf "${tmp_dir}"; die "arch mismatch: installed ${current_arch}, package ${target_arch}"
    fi
    if [ -n "${current_vermagic}" ] && [ "${target_vermagic}" != "${current_vermagic}" ]; then
        rm -rf "${tmp_dir}"; die "kernel_vermagic mismatch: installed '${current_vermagic}', package '${target_vermagic}'"
    fi

    if version_lt "${target_version}" "${current_version}"; then
        if version_lt "${target_version}" "${current_min_version}"; then
            rm -rf "${tmp_dir}"
            die "downgrade to ${target_version} is below allowed min_version ${current_min_version}"
        fi
    fi

    local target_configs="${tmp_dir}/vuprs/configs"
    local current_configs="${VUPRS_ROOT}/configs"
    [ -d "${target_configs}" ] || { rm -rf "${tmp_dir}"; die "package missing vuprs/configs"; }
    [ -d "${current_configs}" ] || { rm -rf "${tmp_dir}"; die "installed configs directory missing"; }

    local file_name current_file target_file diff_status
    for target_file in "${target_configs}"/*.json; do
        [ -f "${target_file}" ] || continue
        file_name="$(basename "${target_file}")"
        [ "${file_name}" = "array_config.json" ] && continue
        current_file="${current_configs}/${file_name}"
        if [ ! -f "${current_file}" ]; then
            rm -rf "${tmp_dir}"
            die "installed config missing: ${file_name}"
        fi
        if [ "${file_name}" = "server_config.json" ]; then
            if ! diff -u <(grep -v -E '"update-token"|"update-port"' "${current_file}") \
                         <(grep -v -E '"update-token"|"update-port"' "${target_file}") >/dev/null; then
                rm -rf "${tmp_dir}"
                die "config changed in package: ${file_name}"
            fi
        else
            if ! diff -u "${current_file}" "${target_file}" >/dev/null; then
                rm -rf "${tmp_dir}"
                die "config changed in package: ${file_name}"
            fi
        fi
    done
    for current_file in "${current_configs}"/*.json; do
        [ -f "${current_file}" ] || continue
        file_name="$(basename "${current_file}")"
        [ "${file_name}" = "array_config.json" ] && continue
        if [ ! -f "${target_configs}/${file_name}" ]; then
            rm -rf "${tmp_dir}"
            die "package config missing: ${file_name}"
        fi
    done

    rm -rf "${tmp_dir}"
    VERIFY_CURRENT_VERSION="${current_version}"
    VERIFY_TARGET_VERSION="${target_version}"
    log "package verified: ${current_version} -> ${target_version}"
    return 0
}

is_systemd_mode()
{
    if command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet "${SERVICE_NAME}" 2>/dev/null; then
        return 0
    fi
    return 1
}

stop_server()
{
    local mode="$1"
    if [ "${mode}" = "systemd" ]; then
        systemctl stop "${SERVICE_NAME}" >/dev/null 2>&1 || return 1
        for _ in $(seq 1 20); do
            systemctl is-active --quiet "${SERVICE_NAME}" 2>/dev/null || return 0
            sleep 0.5
        done
        return 1
    fi

    local pid=""
    if [ -f "${PID_FILE}" ]; then
        pid="$(cat "${PID_FILE}" 2>/dev/null || true)"
    fi
    if [ -n "${pid}" ] && kill -0 "${pid}" 2>/dev/null; then
        if [ -r "/proc/${pid}/cmdline" ] &&
           ! tr '\0' ' ' < "/proc/${pid}/cmdline" | grep -q "server"; then
            pid=""
        fi
    fi
    if [ -z "${pid}" ] && command -v pgrep >/dev/null 2>&1; then
        pid="$(pgrep -f "server --server-config" 2>/dev/null | head -n 1 || true)"
    fi
    if [ -n "${pid}" ] && kill -0 "${pid}" 2>/dev/null; then
        kill -TERM "${pid}" 2>/dev/null || true
        for _ in $(seq 1 20); do
            kill -0 "${pid}" 2>/dev/null || break
            sleep 0.5
        done
        if kill -0 "${pid}" 2>/dev/null; then
            kill -KILL "${pid}" 2>/dev/null || true
        fi
    fi
    return 0
}

start_server()
{
    local mode="$1"
    if [ "${mode}" = "systemd" ]; then
        systemctl start "${SERVICE_NAME}" >/dev/null 2>&1 || return 1
        return 0
    fi
    mkdir -p "${STAGING_ROOT}" 2>/dev/null || true
    if command -v setsid >/dev/null 2>&1; then
        ( cd "${VUPRS_ROOT}" && setsid bash "${VUPRS_ROOT}/scripts/runtime/run_server.sh" \
            >"${STAGING_ROOT}/server.log" 2>&1 < /dev/null & )
    else
        ( cd "${VUPRS_ROOT}" && nohup bash "${VUPRS_ROOT}/scripts/runtime/run_server.sh" \
            >"${STAGING_ROOT}/server.log" 2>&1 < /dev/null & )
    fi
    return 0
}

server_healthy()
{
    local mode="$1"
    local port="8080"
    if [ -f "${VUPRS_ROOT}/configs/server_config.json" ]; then
        local parsed
        parsed="$(sed -n 's/.*"port"[[:space:]]*:[[:space:]]*"\([0-9][0-9]*\)".*/\1/p' \
            "${VUPRS_ROOT}/configs/server_config.json" | head -n 1)"
        [ -n "${parsed}" ] && port="${parsed}"
    fi
    if [ "${mode}" = "systemd" ]; then
        systemctl is-active --quiet "${SERVICE_NAME}" 2>/dev/null || return 1
    else
        local pid=""
        [ -f "${PID_FILE}" ] && pid="$(cat "${PID_FILE}" 2>/dev/null || true)"
        if [ -z "${pid}" ] || ! kill -0 "${pid}" 2>/dev/null; then
            return 1
        fi
    fi
    if command -v timeout >/dev/null 2>&1; then
        timeout 1 bash -c "exec 3<>/dev/tcp/127.0.0.1/${port}" >/dev/null 2>&1 || return 1
    fi
    return 0
}

wait_healthy()
{
    local mode="$1"
    local i
    for i in $(seq 1 20); do
        if server_healthy "${mode}"; then
            return 0
        fi
        sleep 1
    done
    return 1
}

apply_update()
{
    local package="$1"
    local expected_sha="$2"
    local mode="manual"

    verify_package "${package}" "${expected_sha}" || return 1
    local from_version="${VERIFY_CURRENT_VERSION}"
    local to_version="${VERIFY_TARGET_VERSION}"

    mkdir -p "${STAGING_ROOT}" || die "cannot create ${STAGING_ROOT}"
    local lock_file="${STAGING_ROOT}/lock"
    if command -v flock >/dev/null 2>&1; then
        exec 9>"${lock_file}"
        flock -n 9 || die "another update is already running"
    fi

    if is_systemd_mode; then
        mode="systemd"
    fi
    log "restart mode: ${mode}"

    local work_dir
    work_dir="$(mktemp -d "${STAGING_ROOT}/apply.XXXXXX")" || die "cannot create temporary directory"
    if ! tar -xzf "${package}" -C "${work_dir}" --no-same-owner vuprs/server vuprs/version.json 2>/dev/null; then
        rm -rf "${work_dir}"
        die "cannot extract server/version.json from package"
    fi
    [ -f "${work_dir}/vuprs/server" ] || { rm -rf "${work_dir}"; die "package missing server"; }
    [ -f "${work_dir}/vuprs/version.json" ] || { rm -rf "${work_dir}"; die "package missing version.json"; }
    chmod 0755 "${work_dir}/vuprs/server"

    local backup_dir="${STAGING_ROOT}/backup"
    rm -rf "${backup_dir}"
    mkdir -p "${backup_dir}" || die "cannot create backup directory"
    cp -p "${VUPRS_ROOT}/server" "${backup_dir}/server" || { rm -rf "${work_dir}"; die "cannot back up server"; }
    local had_version_json=0
    if [ -f "${VUPRS_ROOT}/version.json" ]; then
        cp -p "${VUPRS_ROOT}/version.json" "${backup_dir}/version.json" || { rm -rf "${work_dir}"; die "cannot back up version.json"; }
        had_version_json=1
    fi

    write_state "applying" "${from_version}" "${to_version}" "applying update" || true

    # Give the running server a moment to send the UPDATE_RESULT response.
    sleep 2

    if ! stop_server "${mode}"; then
        rm -rf "${work_dir}"
        write_state "failed" "${from_version}" "${to_version}" "failed to stop server" || true
        die "failed to stop server"
    fi

    log "replacing server and version.json"
    if ! cp -f "${work_dir}/vuprs/server" "${STAGING_ROOT}/server.new" || \
       ! mv -f "${STAGING_ROOT}/server.new" "${VUPRS_ROOT}/server"; then
        rm -rf "${work_dir}"
        start_server "${mode}" || true
        write_state "failed" "${from_version}" "${to_version}" "failed to replace server" || true
        die "failed to replace server"
    fi
    chmod 0755 "${VUPRS_ROOT}/server"
    if ! cp -f "${work_dir}/vuprs/version.json" "${STAGING_ROOT}/version.json.new" || \
       ! mv -f "${STAGING_ROOT}/version.json.new" "${VUPRS_ROOT}/version.json"; then
        cp -p "${backup_dir}/server" "${VUPRS_ROOT}/server" 2>/dev/null || true
        if [ "${had_version_json}" -eq 1 ]; then
            cp -p "${backup_dir}/version.json" "${VUPRS_ROOT}/version.json" 2>/dev/null || true
        else
            rm -f "${VUPRS_ROOT}/version.json"
        fi
        start_server "${mode}" || true
        rm -rf "${work_dir}"
        write_state "rolled_back" "${from_version}" "${to_version}" "failed to replace version.json" || true
        die "failed to replace version.json"
    fi
    chmod 0644 "${VUPRS_ROOT}/version.json"
    rm -rf "${work_dir}"

    log "starting server"
    start_server "${mode}" || {
        write_state "failed" "${from_version}" "${to_version}" "failed to start server" || true
        die "failed to start server"
    }

    if wait_healthy "${mode}"; then
        log "update applied: ${from_version} -> ${to_version}"
        write_state "success" "${from_version}" "${to_version}" "update applied" || true
        rm -f "${STAGING_ROOT}/package.tar.gz" "${STAGING_ROOT}/package.meta"
        return 0
    fi

    log "health check failed; rolling back"
    stop_server "${mode}" || true
    cp -p "${backup_dir}/server" "${VUPRS_ROOT}/server" 2>/dev/null || true
    chmod 0755 "${VUPRS_ROOT}/server" 2>/dev/null || true
    if [ "${had_version_json}" -eq 1 ]; then
        cp -p "${backup_dir}/version.json" "${VUPRS_ROOT}/version.json" 2>/dev/null || true
    else
        rm -f "${VUPRS_ROOT}/version.json"
    fi
    start_server "${mode}" || true
    write_state "rolled_back" "${from_version}" "${to_version}" "health check failed; rolled back" || true
    die "update failed health check; rolled back to ${from_version}"
}

if [ -z "${ACTION}" ]; then
    usage >&2
    exit 2
fi
if [ -z "${PACKAGE}" ]; then
    die "--package is required"
fi
if [ -z "${EXPECTED_SHA256}" ]; then
    die "--sha256 is required"
fi

case "${ACTION}" in
    verify)
        verify_package "${PACKAGE}" "${EXPECTED_SHA256}"
        ;;
    apply)
        apply_update "${PACKAGE}" "${EXPECTED_SHA256}"
        ;;
    *)
        usage >&2
        exit 2
        ;;
esac
