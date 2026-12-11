#!/usr/bin/env bash
# AcceptanceHub 容器入口：后端（127.0.0.1:18124）+ nginx（0.0.0.0:8080）
# 设计要点：
#   - 后端只监听回环，外部只能经 nginx 进入（反代是唯一入口）
#   - 后端就绪后再起 nginx，避免启动期 502 被健康检查当成故障
#   - SIGTERM 时先停 nginx 再停后端，让 SQLite 正常收尾（WAL checkpoint）
set -euo pipefail

log() { printf '[entrypoint] %s\n' "$*"; }

# 若调用方带了参数（docker run IMAGE sh -c "..."），执行它而不是启动服务（BB4-F01）
if [ "$#" -gt 0 ]; then
    exec "$@"
fi

: "${AH_DB_DIR:=/app/db}"
export AH_DB_DIR

DB_PATH="${AH_DB_PATH:-/data/accepthub.db}"
API_PORT="${AH_API_PORT:-18124}"
API_HOST="${AH_API_HOST:-127.0.0.1}"

mkdir -p "$(dirname "${DB_PATH}")"

log "build_id=${AH_BUILD_ID:-unknown} version=$(/app/accepthub-server --build-info)"
log "db=${DB_PATH} db_dir=${AH_DB_DIR} api=${API_HOST}:${API_PORT} web=:8080"

if [ -n "${AH_INVITE:-}" ]; then
    log "invite: AH_INVITE 已配置（注册用）"
else
    log "invite: 未配置 AH_INVITE —— 若库内没有 invite_code，注册会被拒绝（见交付文档验收清单）"
fi

# ---- 后端 ----
/app/accepthub-server --db "${DB_PATH}" --host "${API_HOST}" --port "${API_PORT}" &
BACKEND_PID=$!

cleanup() {
    log "stopping (backend=${BACKEND_PID})"
    kill -TERM "${BACKEND_PID}" 2>/dev/null || true
    wait "${BACKEND_PID}" 2>/dev/null || true
}
trap cleanup TERM INT

for _ in $(seq 1 120); do
    if curl -fsS "http://${API_HOST}:${API_PORT}/api/v1/health" >/dev/null 2>&1; then
        log "backend ready: $(curl -fsS "http://${API_HOST}:${API_PORT}/api/v1/health")"
        break
    fi
    if ! kill -0 "${BACKEND_PID}" 2>/dev/null; then
        log "ERROR: 后端提前退出，容器终止"
        exit 1
    fi
    sleep 0.5
done

if ! curl -fsS "http://${API_HOST}:${API_PORT}/api/v1/health" >/dev/null 2>&1; then
    log "ERROR: 后端在 60s 内未就绪，容器终止"
    exit 1
fi

# ---- nginx（前台）----
nginx -g 'daemon off;' &
NGINX_PID=$!

wait -n "${BACKEND_PID}" "${NGINX_PID}" || true

log "one of the processes exited, shutting down the other"
kill -TERM "${NGINX_PID}" "${BACKEND_PID}" 2>/dev/null || true
wait || true
