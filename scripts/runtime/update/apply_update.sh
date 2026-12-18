#!/bin/bash
# Verify and apply a BeamEdge server update package.
#
# The update replaces beamedge/server, beamedge/version.json, the updater files
# under beamedge/scripts/update/, the startup script
# beamedge/scripts/runtime/run_server.sh, xdma.ko, fftw3/ and rknpu2/.
# In --force mode it also replaces beamedge/configs/hardware/fpga_config.json.
# In systemd mode, /etc/systemd/system/beamedge-server.service is atomically
# refreshed when it differs from the rendered package template. Other configs,
# the model and systemd drop-ins are not replaced.
#
# JSON parsing/writing, config comparison, version checks and SHA-256 are
# implemented by the companion C++ helper beamedge-update-tool in this directory;
# this script only handles tar extraction and process/service orchestration.
#
# Usage:
#   sudo bash scripts/update/apply_update.sh --verify --package FILE --sha256 HASH [--force]
#   sudo bash scripts/update/apply_update.sh --apply  --package FILE --sha256 HASH [--force]

set -u -o pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BEAMEDGE_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
cd "${BEAMEDGE_ROOT}" || exit 1

HELPER="${SCRIPT_DIR}/beamedge-update-tool"
STATE_FILE="${BEAMEDGE_ROOT}/update_state.json"
STAGING_ROOT="${BEAMEDGE_ROOT}/.update"
PID_FILE="/run/beamedge.pid"
SERVICE_NAME="beamedge-server"
SERVICE_FILE="/etc/systemd/system/${SERVICE_NAME}.service"

ACTION=""
PACKAGE=""
EXPECTED_SHA256=""
FROM_VERSION=""
TARGET_JSON=""
FORCE=0
APPLY_ACTIVE=0
APPLY_FINALIZED=0

usage()
{
    cat <<EOF
Usage: $0 --verify|--apply --package FILE --sha256 HASH [--force]

Options:
  --verify          Validate the package against the installed server
  --apply           Validate, stop the server, replace files and restart
  --package FILE    Release tarball (BeamEdge-Server-<version>-aarch64.tar.gz)
  --sha256 HASH     Expected SHA-256 of the tarball
  --force           Skip the hardware config equality check and replace
                    configs/hardware/fpga_config.json as well
  -h, --help        Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --verify) ACTION="verify"; shift ;;
        --apply) ACTION="apply"; shift ;;
        --force) FORCE=1; shift ;;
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

write_state()
{
    local state="$1"
    local message="$2"
    local target_json="${3:-}"
    local args=(--file "${STATE_FILE}" --state "${state}" --root "${BEAMEDGE_ROOT}" --message "${message}")
    if [ -n "${FROM_VERSION}" ]; then
        args+=(--from-version "${FROM_VERSION}")
    fi
    if [ -n "${target_json}" ]; then
        args+=(--target-json "${target_json}")
    fi
    mkdir -p "${STAGING_ROOT}" 2>/dev/null || true
    "${HELPER}" write-state "${args[@]}" || true
}

replace_file()
{
    local src="$1"
    local dst="$2"
    local mode="$3"
    local tmp
    tmp="$(mktemp "${STAGING_ROOT}/replace.XXXXXX")" || return 1
    if ! cp -f "${src}" "${tmp}" || ! chmod "${mode}" "${tmp}" || ! mv -f "${tmp}" "${dst}"; then
        rm -f "${tmp}"
        return 1
    fi
    return 0
}

replace_dir()
{
    local src="$1"
    local dst="$2"
    local tmp_new tmp_old
    tmp_new="$(mktemp -d "${STAGING_ROOT}/dirnew.XXXXXX")" || return 1
    tmp_old="$(mktemp -d "${STAGING_ROOT}/dirold.XXXXXX")" || { rm -rf "${tmp_new}"; return 1; }
    rmdir "${tmp_old}" 2>/dev/null || true
    if ! cp -a "${src}/." "${tmp_new}/"; then
        rm -rf "${tmp_new}" "${tmp_old}"
        return 1
    fi
    if [ -e "${dst}" ]; then
        if ! mv "${dst}" "${tmp_old}"; then
            rm -rf "${tmp_new}" "${tmp_old}"
            return 1
        fi
    fi
    if ! mv "${tmp_new}" "${dst}"; then
        if [ -e "${tmp_old}" ]; then
            mv "${tmp_old}" "${dst}" 2>/dev/null || true
        fi
        rm -rf "${tmp_new}"
        return 1
    fi
    rm -rf "${tmp_old}"
    return 0
}

render_service_unit()
{
    local template="$1"
    local out="$2"
    local escaped_root
    escaped_root="$(printf '%s' "${BEAMEDGE_ROOT}" | sed 's/[\\&|]/\\&/g')" || return 1
    sed "s|@BEAMEDGE_DIR@|${escaped_root}|g" "${template}" > "${out}"
}

replace_service_unit()
{
    local src="$1"
    local dir tmp
    dir="$(dirname "${SERVICE_FILE}")"
    tmp="$(mktemp "${dir}/.${SERVICE_NAME}.service.XXXXXX")" || return 1
    if ! cp -f "${src}" "${tmp}" || ! chmod 0644 "${tmp}" || ! mv -f "${tmp}" "${SERVICE_FILE}"; then
        rm -f "${tmp}"
        return 1
    fi
    return 0
}

restore_service_unit()
{
    local backup="$1"
    [ -f "${backup}" ] || return 0
    replace_service_unit "${backup}" || return 1
    if command -v systemctl >/dev/null 2>&1; then
        systemctl daemon-reload >/dev/null 2>&1 || return 1
    fi
    return 0
}

verify_package()
{
    local package="$1"
    local expected_sha="$2"

    [ -f "${package}" ] || die "package not found: ${package}"
    [ -n "${expected_sha}" ] || die "SHA-256 is required"
    [ -x "${HELPER}" ] || die "update helper not found: ${HELPER}"

    "${HELPER}" verify-sha256 --file "${package}" --sha256 "${expected_sha}" || return 1

    local list_file="${STAGING_ROOT}/tar-list.txt"
    mkdir -p "${STAGING_ROOT}" || die "cannot create ${STAGING_ROOT}"
    tar -tzf "${package}" > "${list_file}" 2>/dev/null || { rm -f "${list_file}"; die "invalid tar.gz package"; }
    if grep -Ev '^beamedge(/|$)' "${list_file}" | grep -q .; then
        rm -f "${list_file}"
        die "package contains paths outside beamedge/"
    fi
    if grep -Eq '(^|/)\.\.(/|$)' "${list_file}"; then
        rm -f "${list_file}"
        die "package contains unsafe path"
    fi
    grep -qx 'beamedge/server' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/server"; }
    grep -qx 'beamedge/version.json' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/version.json"; }
    grep -qx 'beamedge/scripts/update/apply_update.sh' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/scripts/update/apply_update.sh"; }
    grep -qx 'beamedge/scripts/update/beamedge-update-tool' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/scripts/update/beamedge-update-tool"; }
    grep -qx 'beamedge/scripts/runtime/run_server.sh' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/scripts/runtime/run_server.sh"; }
    grep -qx 'beamedge/scripts/setup/beamedge-server.service.template' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/scripts/setup/beamedge-server.service.template"; }
    grep -qx 'beamedge/xdma.ko' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/xdma.ko"; }
    grep -Eq '^beamedge/fftw3/.' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/fftw3 files"; }
    grep -Eq '^beamedge/rknpu2/.' "${list_file}" || { rm -f "${list_file}"; die "package missing beamedge/rknpu2 files"; }
    rm -f "${list_file}"

    local tmp_dir
    tmp_dir="$(mktemp -d "${STAGING_ROOT}/verify.XXXXXX")" || die "cannot create temporary directory"
    if ! tar -xzf "${package}" -C "${tmp_dir}" --no-same-owner beamedge/version.json beamedge/configs 2>/dev/null; then
        rm -rf "${tmp_dir}"
        die "cannot extract version.json/configs from package"
    fi

    local helper_args=(verify-package --root "${BEAMEDGE_ROOT}" --extracted "${tmp_dir}")
    if [ "${FORCE}" -eq 1 ]; then
        helper_args+=(--force)
    fi
    if ! "${HELPER}" "${helper_args[@]}"; then
        rm -rf "${tmp_dir}"
        return 1
    fi

    rm -rf "${tmp_dir}"
    log "package verified"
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
        ( cd "${BEAMEDGE_ROOT}" && setsid bash "${BEAMEDGE_ROOT}/scripts/runtime/run_server.sh" \
            >"${STAGING_ROOT}/server.log" 2>&1 < /dev/null & )
    else
        ( cd "${BEAMEDGE_ROOT}" && nohup bash "${BEAMEDGE_ROOT}/scripts/runtime/run_server.sh" \
            >"${STAGING_ROOT}/server.log" 2>&1 < /dev/null & )
    fi
    return 0
}

server_healthy()
{
    local mode="$1"
    local port
    port="$("${HELPER}" get-port --root "${BEAMEDGE_ROOT}" 2>/dev/null || echo 8080)"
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

rollback_server()
{
    local mode="$1"
    local backup_dir="$2"
    local had_version_json="$3"
    local had_fpga_config="${4:-0}"
    stop_server "${mode}" || true
    cp -p "${backup_dir}/server" "${BEAMEDGE_ROOT}/server" 2>/dev/null || true
    chmod 0755 "${BEAMEDGE_ROOT}/server" 2>/dev/null || true
    if [ "${had_version_json}" -eq 1 ]; then
        cp -p "${backup_dir}/version.json" "${BEAMEDGE_ROOT}/version.json" 2>/dev/null || true
    else
        rm -f "${BEAMEDGE_ROOT}/version.json"
    fi
    if [ "${had_fpga_config}" -eq 1 ]; then
        cp -p "${backup_dir}/configs/hardware/fpga_config.json" \
            "${BEAMEDGE_ROOT}/configs/hardware/fpga_config.json" 2>/dev/null || true
    fi
    if [ -f "${backup_dir}/scripts/update/apply_update.sh" ]; then
        replace_file "${backup_dir}/scripts/update/apply_update.sh" \
            "${BEAMEDGE_ROOT}/scripts/update/apply_update.sh" 0755 || true
    fi
    if [ -f "${backup_dir}/scripts/update/beamedge-update-tool" ]; then
        replace_file "${backup_dir}/scripts/update/beamedge-update-tool" \
            "${BEAMEDGE_ROOT}/scripts/update/beamedge-update-tool" 0755 || true
    fi
    if [ -f "${backup_dir}/scripts/runtime/run_server.sh" ]; then
        replace_file "${backup_dir}/scripts/runtime/run_server.sh" \
            "${BEAMEDGE_ROOT}/scripts/runtime/run_server.sh" 0755 || true
    fi
    if [ -f "${backup_dir}/xdma.ko" ]; then
        replace_file "${backup_dir}/xdma.ko" "${BEAMEDGE_ROOT}/xdma.ko" 0644 || true
    fi
    if [ -d "${backup_dir}/fftw3" ]; then
        replace_dir "${backup_dir}/fftw3" "${BEAMEDGE_ROOT}/fftw3" || true
    fi
    if [ -d "${backup_dir}/rknpu2" ]; then
        replace_dir "${backup_dir}/rknpu2" "${BEAMEDGE_ROOT}/rknpu2" || true
    fi
    if [ -f "${backup_dir}/${SERVICE_NAME}.service" ]; then
        restore_service_unit "${backup_dir}/${SERVICE_NAME}.service" || true
    fi
    start_server "${mode}" || true
}

pcie_xilinx_present()
{
    local vendor
    for vendor in /sys/bus/pci/devices/*/vendor; do
        [ -r "${vendor}" ] || continue
        if [ "$(cat "${vendor}" 2>/dev/null)" = "0x10ee" ]; then
            return 0
        fi
    done
    return 1
}

ensure_pcie_visible()
{
    if pcie_xilinx_present; then
        return 0
    fi
    if [ -w /sys/bus/pci/rescan ]; then
        log "Xilinx PCIe device not detected; rescanning PCIe bus"
        echo 1 > /sys/bus/pci/rescan 2>/dev/null || true
        for _ in $(seq 1 20); do
            if pcie_xilinx_present; then
                return 0
            fi
            sleep 0.1
        done
    fi
    return 1
}

reboot_for_forced_update()
{
    local target_json="$1"
    local message="$2"
    APPLY_FINALIZED=1
    if command -v systemctl >/dev/null 2>&1 && systemctl is-enabled --quiet "${SERVICE_NAME}" 2>/dev/null; then
        write_state "success" "${message}" "${target_json}"
        sync
        log "rebooting system"
        systemctl reboot >/dev/null 2>&1 || reboot || true
        return 0
    fi
    write_state "success" "forced update applied; reboot required" "${target_json}"
    sync
    log "manual mode: automatic reboot skipped; start the server manually"
    return 0
}

on_apply_exit()
{
    if [ "${APPLY_ACTIVE}" -eq 1 ] && [ "${APPLY_FINALIZED}" -eq 0 ]; then
        write_state "failed" "updater exited before completing" "${TARGET_JSON}"
    fi
}

apply_update()
{
    local package="$1"
    local expected_sha="$2"
    local mode="manual"
    APPLY_ACTIVE=1
    APPLY_FINALIZED=0
    trap on_apply_exit EXIT

    verify_package "${package}" "${expected_sha}" || return 1

    FROM_VERSION="$("${HELPER}" get-version --root "${BEAMEDGE_ROOT}" 2>/dev/null || true)"
    if [ -z "${FROM_VERSION}" ]; then
        FROM_VERSION="unknown"
    fi

    mkdir -p "${STAGING_ROOT}" || die "cannot create ${STAGING_ROOT}"
    local lock_file="${STAGING_ROOT}/lock"
    if command -v flock >/dev/null 2>&1; then
        exec 9>"${lock_file}"
        if ! flock -n 9; then
            APPLY_ACTIVE=0
            die "another update is already running"
        fi
    fi

    if is_systemd_mode; then
        mode="systemd"
    fi
    log "restart mode: ${mode}"

    local work_dir
    work_dir="$(mktemp -d "${STAGING_ROOT}/apply.XXXXXX")" || die "cannot create temporary directory"
    local extract_files=(beamedge/server beamedge/version.json \
        beamedge/scripts/update/apply_update.sh beamedge/scripts/update/beamedge-update-tool \
        beamedge/scripts/runtime/run_server.sh \
        beamedge/scripts/setup/beamedge-server.service.template \
        beamedge/xdma.ko beamedge/fftw3 beamedge/rknpu2)
    if [ "${FORCE}" -eq 1 ]; then
        extract_files+=(beamedge/configs/hardware/fpga_config.json)
    fi
    if ! tar -xzf "${package}" -C "${work_dir}" --no-same-owner "${extract_files[@]}" 2>/dev/null; then
        rm -rf "${work_dir}"
        die "cannot extract update files from package"
    fi
    local update_script_src="${work_dir}/beamedge/scripts/update/apply_update.sh"
    local update_helper_src="${work_dir}/beamedge/scripts/update/beamedge-update-tool"
    local run_script_src="${work_dir}/beamedge/scripts/runtime/run_server.sh"
    local service_template_src="${work_dir}/beamedge/scripts/setup/beamedge-server.service.template"
    local desired_service_unit="${work_dir}/${SERVICE_NAME}.service"
    local xdma_src="${work_dir}/beamedge/xdma.ko"
    local fftw_dir_src="${work_dir}/beamedge/fftw3"
    local rknpu_dir_src="${work_dir}/beamedge/rknpu2"
    [ -f "${work_dir}/beamedge/server" ] || { rm -rf "${work_dir}"; die "package missing server"; }
    [ -f "${work_dir}/beamedge/version.json" ] || { rm -rf "${work_dir}"; die "package missing version.json"; }
    [ -f "${update_script_src}" ] || { rm -rf "${work_dir}"; die "package missing update script"; }
    [ -f "${update_helper_src}" ] || { rm -rf "${work_dir}"; die "package missing update helper"; }
    [ -f "${run_script_src}" ] || { rm -rf "${work_dir}"; die "package missing run_server.sh"; }
    [ -f "${service_template_src}" ] || { rm -rf "${work_dir}"; die "package missing service unit template"; }
    [ -f "${xdma_src}" ] || { rm -rf "${work_dir}"; die "package missing xdma.ko"; }
    [ -d "${fftw_dir_src}" ] || { rm -rf "${work_dir}"; die "package missing fftw3"; }
    [ -d "${rknpu_dir_src}" ] || { rm -rf "${work_dir}"; die "package missing rknpu2"; }
    if [ "${FORCE}" -eq 1 ] && [ ! -f "${work_dir}/beamedge/configs/hardware/fpga_config.json" ]; then
        rm -rf "${work_dir}"
        die "package missing configs/hardware/fpga_config.json"
    fi
    chmod 0755 "${work_dir}/beamedge/server" "${update_script_src}" "${update_helper_src}" "${run_script_src}"
    if ! bash -n "${update_script_src}" ||
       ! bash -n "${run_script_src}" ||
       ! "${update_helper_src}" --help >/dev/null 2>&1; then
        rm -rf "${work_dir}"
        die "invalid update script/helper in package"
    fi
    if ! render_service_unit "${service_template_src}" "${desired_service_unit}" ||
       [ ! -s "${desired_service_unit}" ] ||
       grep -q '@BEAMEDGE_DIR@' "${desired_service_unit}"; then
        rm -rf "${work_dir}"
        die "invalid systemd service unit template in package"
    fi
    local target_json="${work_dir}/beamedge/version.json"
    TARGET_JSON="${target_json}"

    local backup_dir="${STAGING_ROOT}/backup"
    rm -rf "${backup_dir}"
    mkdir -p "${backup_dir}" || die "cannot create backup directory"
    cp -p "${BEAMEDGE_ROOT}/server" "${backup_dir}/server" || { rm -rf "${work_dir}"; die "cannot back up server"; }
    local had_version_json=0
    if [ -f "${BEAMEDGE_ROOT}/version.json" ]; then
        cp -p "${BEAMEDGE_ROOT}/version.json" "${backup_dir}/version.json" || { rm -rf "${work_dir}"; die "cannot back up version.json"; }
        had_version_json=1
    fi
    local had_fpga_config=0
    if [ "${FORCE}" -eq 1 ]; then
        mkdir -p "${backup_dir}/configs/hardware" || { rm -rf "${work_dir}"; die "cannot create hardware config backup directory"; }
        if [ -f "${BEAMEDGE_ROOT}/configs/hardware/fpga_config.json" ]; then
            cp -p "${BEAMEDGE_ROOT}/configs/hardware/fpga_config.json" \
                "${backup_dir}/configs/hardware/fpga_config.json" || { rm -rf "${work_dir}"; die "cannot back up hardware config"; }
            had_fpga_config=1
        fi
    fi
    local updater_backup_dir="${backup_dir}/scripts/update"
    mkdir -p "${updater_backup_dir}" || { rm -rf "${work_dir}"; die "cannot create update script backup directory"; }
    cp -p "${BEAMEDGE_ROOT}/scripts/update/apply_update.sh" "${updater_backup_dir}/apply_update.sh" || \
        { rm -rf "${work_dir}"; die "cannot back up update script"; }
    cp -p "${BEAMEDGE_ROOT}/scripts/update/beamedge-update-tool" "${updater_backup_dir}/beamedge-update-tool" || \
        { rm -rf "${work_dir}"; die "cannot back up update helper"; }
    chmod 0755 "${updater_backup_dir}/beamedge-update-tool" 2>/dev/null || true
    mkdir -p "${backup_dir}/scripts/runtime" || { rm -rf "${work_dir}"; die "cannot create runtime script backup directory"; }
    cp -p "${BEAMEDGE_ROOT}/scripts/runtime/run_server.sh" "${backup_dir}/scripts/runtime/run_server.sh" || \
        { rm -rf "${work_dir}"; die "cannot back up run_server.sh"; }
    cp -p "${BEAMEDGE_ROOT}/xdma.ko" "${backup_dir}/xdma.ko" || \
        { rm -rf "${work_dir}"; die "cannot back up xdma.ko"; }
    cp -a "${BEAMEDGE_ROOT}/fftw3" "${backup_dir}/fftw3" || \
        { rm -rf "${work_dir}"; die "cannot back up fftw3"; }
    cp -a "${BEAMEDGE_ROOT}/rknpu2" "${backup_dir}/rknpu2" || \
        { rm -rf "${work_dir}"; die "cannot back up rknpu2"; }
    local service_unit_changed=0
    if [ "${mode}" = "systemd" ] && [ -f "${SERVICE_FILE}" ]; then
        if ! cmp -s "${desired_service_unit}" "${SERVICE_FILE}"; then
            cp -p "${SERVICE_FILE}" "${backup_dir}/${SERVICE_NAME}.service" || \
                { rm -rf "${work_dir}"; die "cannot back up systemd service unit"; }
            service_unit_changed=1
        fi
    fi
    # Use the backed-up helper for the rest of this apply run.
    HELPER="${updater_backup_dir}/beamedge-update-tool"

    write_state "applying" "applying update" "${target_json}"

    # Give the running server a moment to send the UPDATE_RESULT response.
    sleep 2

    if ! stop_server "${mode}"; then
        start_server "${mode}" || true
        APPLY_FINALIZED=1
        write_state "failed" "failed to stop server" "${target_json}"
        rm -rf "${work_dir}"
        die "failed to stop server"
    fi

    log "replacing server and version.json"
    if ! cp -f "${work_dir}/beamedge/server" "${STAGING_ROOT}/server.new" || \
       ! mv -f "${STAGING_ROOT}/server.new" "${BEAMEDGE_ROOT}/server"; then
        start_server "${mode}" || true
        APPLY_FINALIZED=1
        write_state "failed" "failed to replace server" "${target_json}"
        rm -rf "${work_dir}"
        die "failed to replace server"
    fi
    chmod 0755 "${BEAMEDGE_ROOT}/server"
    if ! cp -f "${work_dir}/beamedge/version.json" "${STAGING_ROOT}/version.json.new" || \
       ! mv -f "${STAGING_ROOT}/version.json.new" "${BEAMEDGE_ROOT}/version.json"; then
        rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
        APPLY_FINALIZED=1
        write_state "rolled_back" "failed to replace version.json" "${target_json}"
        rm -rf "${work_dir}"
        die "failed to replace version.json"
    fi
    chmod 0644 "${BEAMEDGE_ROOT}/version.json"
    if [ "${FORCE}" -eq 1 ]; then
        log "replacing configs/hardware/fpga_config.json"
        if ! cp -f "${work_dir}/beamedge/configs/hardware/fpga_config.json" "${STAGING_ROOT}/fpga_config.json.new" || \
           ! mv -f "${STAGING_ROOT}/fpga_config.json.new" "${BEAMEDGE_ROOT}/configs/hardware/fpga_config.json"; then
            rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
            APPLY_FINALIZED=1
            write_state "rolled_back" "failed to replace hardware config; rolled back" "${target_json}"
            rm -rf "${work_dir}"
            die "failed to replace hardware config; rolled back"
        fi
        chmod 0644 "${BEAMEDGE_ROOT}/configs/hardware/fpga_config.json"
    fi
    log "replacing update scripts"
    if ! replace_file "${update_script_src}" \
                      "${BEAMEDGE_ROOT}/scripts/update/apply_update.sh" 0755 || \
       ! replace_file "${update_helper_src}" \
                      "${BEAMEDGE_ROOT}/scripts/update/beamedge-update-tool" 0755; then
        rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
        APPLY_FINALIZED=1
        write_state "rolled_back" "failed to replace update scripts; rolled back" "${target_json}"
        rm -rf "${work_dir}"
        die "failed to replace update scripts; rolled back"
    fi
    log "replacing runtime files"
    if ! replace_file "${run_script_src}" \
                      "${BEAMEDGE_ROOT}/scripts/runtime/run_server.sh" 0755 || \
       ! replace_file "${xdma_src}" "${BEAMEDGE_ROOT}/xdma.ko" 0644 || \
       ! replace_dir "${fftw_dir_src}" "${BEAMEDGE_ROOT}/fftw3" || \
       ! replace_dir "${rknpu_dir_src}" "${BEAMEDGE_ROOT}/rknpu2"; then
        rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
        APPLY_FINALIZED=1
        write_state "rolled_back" "failed to replace runtime files; rolled back" "${target_json}"
        rm -rf "${work_dir}"
        die "failed to replace runtime files; rolled back"
    fi
    if [ "${service_unit_changed}" -eq 1 ]; then
        log "updating systemd service unit"
        if ! replace_service_unit "${desired_service_unit}" || \
           ! systemctl daemon-reload >/dev/null 2>&1; then
            rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
            APPLY_FINALIZED=1
            write_state "rolled_back" "failed to update systemd service unit; rolled back" "${target_json}"
            rm -rf "${work_dir}"
            die "failed to update systemd service unit; rolled back"
        fi
    fi

    if [ "${FORCE}" -eq 1 ] && ! ensure_pcie_visible; then
        log "PCIe device is not enumerated after forced update; rebooting"
        reboot_for_forced_update "${target_json}" "forced update applied; rebooting"
        rm -rf "${work_dir}"
        return 0
    fi

    log "starting server"
    if ! start_server "${mode}"; then
        if [ "${FORCE}" -eq 1 ]; then
            log "starting server failed after forced update; rebooting"
            stop_server "${mode}" || true
            reboot_for_forced_update "${target_json}" "forced update applied; rebooting"
            rm -rf "${work_dir}"
            return 0
        fi
        log "starting server failed; rolling back"
        rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
        APPLY_FINALIZED=1
        write_state "rolled_back" "failed to start server; rolled back" "${target_json}"
        rm -rf "${work_dir}"
        die "failed to start server; rolled back"
    fi

    if wait_healthy "${mode}"; then
        log "update applied"
        APPLY_FINALIZED=1
        write_state "success" "$([ "${FORCE}" -eq 1 ] && echo "forced update applied" || echo "update applied")" "${target_json}"
        rm -f "${STAGING_ROOT}/package.tar.gz" "${STAGING_ROOT}/package.meta"
        rm -rf "${work_dir}"
        return 0
    fi

    if [ "${FORCE}" -eq 1 ]; then
        log "health check failed after forced update; rebooting"
        stop_server "${mode}" || true
        reboot_for_forced_update "${target_json}" "forced update applied; rebooting"
        rm -rf "${work_dir}"
        return 0
    fi

    log "health check failed; rolling back"
    rollback_server "${mode}" "${backup_dir}" "${had_version_json}" "${had_fpga_config}"
    APPLY_FINALIZED=1
    write_state "rolled_back" "health check failed; rolled back" "${target_json}"
    rm -rf "${work_dir}"
    die "update failed health check; rolled back"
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
if [ ! -x "${HELPER}" ]; then
    [ -f "${HELPER}" ] && chmod +x "${HELPER}" 2>/dev/null || true
fi
[ -x "${HELPER}" ] || die "update helper not found or not executable: ${HELPER}"

case "${ACTION}" in
    verify)
        verify_package "${PACKAGE}" "${EXPECTED_SHA256}" || exit 1
        ;;
    apply)
        apply_update "${PACKAGE}" "${EXPECTED_SHA256}" || exit 1
        ;;
    *)
        usage >&2
        exit 2
        ;;
esac
