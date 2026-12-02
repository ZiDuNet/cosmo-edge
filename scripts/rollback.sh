#!/bin/bash
set -euo pipefail

IFS=$' \t\n'
PATH='/usr/sbin:/usr/bin:/sbin:/bin'
export IFS PATH

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"

if [ -f "${SCRIPT_DIR}/common.sh" ]; then
    # shellcheck source=common.sh
    . "${SCRIPT_DIR}/common.sh"
else
    # rollback.sh is executed from the active installation, whose common.sh
    # resolves COSMO_INSTALL_DIR and COSMO_DATA_DIR consistently with start.sh.
    echo "[ROLLBACK] common.sh is missing" >&2
    exit 1
fi

log_file="${1:-${COSMO_LOG_DIR}/INTE_RUN_now.1}"
active_root="${COSMO_INSTALL_DIR}"
rollback_root="${active_root%/*}/cosmo-rollback"
failed_root="${active_root%/*}/cosmo-failed-$(date +%Y%m%d%H%M%S)"

cosmo_log "ROLLBACK" "Active: ${active_root}" "$log_file"
cosmo_log "ROLLBACK" "Previous: ${rollback_root}" "$log_file"

if [ ! -d "$rollback_root" ] || [ ! -x "${rollback_root}/scripts/start.sh" ]; then
    cosmo_log "ROLLBACK" "No complete rollback snapshot is available" "$log_file"
    exit 1
fi
if [ ! -x "${active_root}/scripts/stop.sh" ]; then
    cosmo_log "ROLLBACK" "Active stop script is missing" "$log_file"
    exit 1
fi

INSTALLPATH="$active_root" COSMO_DATA_DIR="$COSMO_DATA_DIR" \
    "${active_root}/scripts/stop.sh" >>"$log_file" 2>&1 || true

rm -rf -- "$failed_root"
mv -- "$active_root" "$failed_root"
if ! mv -- "$rollback_root" "$active_root"; then
    cosmo_log "ROLLBACK" "Swap failed; restoring the active application" "$log_file"
    mv -- "$failed_root" "$active_root"
    exit 1
fi

cosmo_log "ROLLBACK" "Rollback completed; failed version kept at ${failed_root}" "$log_file"
cd "$active_root/scripts"
INSTALLPATH="$active_root" exec "${active_root}/scripts/start.sh" start "$log_file"
