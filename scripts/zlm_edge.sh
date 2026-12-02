#!/bin/bash
# Start/stop the ZLMediaKit WebSocket-FLV delivery edge.
# It republishes the local SRS RTMP stream so 6/9/16-tile walls are not
# limited by the browser's six HTTP/1.1 connections per origin.
set -u

ACTION="${1:-start}"
ROOT="${COSMO_ROOT:-/nv2/cosmo/Cosmo-编译}"
ZLM_DIR="${ROOT}/runtime/bin/zlm"
PIDFILE="${COSMO_ZLM_PIDFILE:-/tmp/cosmo-zlm.pid}"
CONF="${COSMO_ZLM_CONF:-${COSMO_DATA_DIR:-${ROOT}/data}/runtime/zlm.conf}"
LOGDIR="${COSMO_LOG_DIR:-${COSMO_DATA_DIR:-${ROOT}/data}/log/logs}"

stop() {
  if [ -f "$PIDFILE" ]; then
    pid=$(cat "$PIDFILE" 2>/dev/null || true)
    if [ -n "${pid:-}" ] && kill -0 "$pid" 2>/dev/null; then
      kill -TERM "$pid" 2>/dev/null || true
      for _ in $(seq 1 20); do
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.2
      done
      kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null || true
    fi
    rm -f "$PIDFILE" 2>/dev/null || true
  fi
}

start() {
  if [ ! -x "${ZLM_DIR}/chaoxi_insight_zlm" ]; then
    echo "zlm binary not found: ${ZLM_DIR}/chaoxi_insight_zlm" >&2
    return 1
  fi
  if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE" 2>/dev/null)" 2>/dev/null; then
    echo "zlm already running pid=$(cat "$PIDFILE")"
    return 0
  fi
  mkdir -p "$LOGDIR" "${ZLM_DIR}/www"
  (
    cd "$ZLM_DIR" || exit 1
    LD_LIBRARY_PATH="$ZLM_DIR" setsid nohup ./chaoxi_insight_zlm \
      -c "$CONF" --log-dir "$LOGDIR" \
      >>"${LOGDIR}/zlm.out" 2>&1 </dev/null &
    echo $! > "$PIDFILE"
  )
  for _ in $(seq 1 30); do
    if curl -s -m 1 "http://127.0.0.1:18090/index/api/getServerConfig?secret=cosmo_zlm_edge" >/dev/null; then
      echo "zlm ready pid=$(cat "$PIDFILE")"
      return 0
    fi
    sleep 0.3
  done
  echo "zlm did not become ready" >&2
  return 1
}

case "$ACTION" in
  start) start ;;
  stop) stop ;;
  restart) stop; start ;;
  *) echo "usage: $0 {start|stop|restart}" >&2; exit 2 ;;
esac
