# syntax=docker/dockerfile:1.7
# =============================================================================
# AcceptanceHub 服务端镜像（单容器：nginx 8080 + 内置 sqlite 后端 18124）
#
#   构建上下文：scripts/pack-docker.ps1 生成的 artifacts/packaging/docker-context/
#               （只含 server/ db/ web/ packaging/，不含 node_modules、dist、artifacts）
#   构建参数 ：BUILD_ID（必填，取自 artifacts/build/build.json）、VERSION
#   运行时   ：数据卷 /data（SQLite），环境变量 AH_INVITE / AH_TOKEN_TTL_HOURS / AH_BUILD_ID
#
# 两个最终 target（同一运行时镜像，区别只是前端 dist 从哪来）：
#   final-built     ：stage1 用 node:20-alpine 跑 npm ci && npm run build（标准路径，需能访问 npm registry）
#   final-prebuilt  ：跳过 node 阶段，直接把宿主用同一 BUILD_ID 构建好的 dist/ 拷进镜像
#                     （离线/内网环境、或 Docker Hub 拉不到 node 镜像时用；pack-docker.ps1 会自动降级）
#
#   例：
#     docker build -f packaging/Dockerfile --build-arg BUILD_ID=<id> \
#       -t accepthub:<tag> --target final-built artifacts/packaging/docker-context
#     docker build -f packaging/Dockerfile --build-arg BUILD_ID=<id> \
#       -t accepthub:<tag> --target final-prebuilt artifacts/packaging/docker-context
#
# 为什么后端在镜像里编译：仓库里只有 Windows(MSVC) 产物 accepthub-server.exe，不能跑在
# Linux 容器里。这里用 debian:bookworm-slim + g++ 从 vendored 源码编译出 glibc ELF
# （依赖全部在 server/third_party/，编译阶段不需要联网拉库）。
# 全链路禁用 alpine 运行镜像：musl 与本地 glibc 产物不兼容，也让排障少一类变量。
# =============================================================================

ARG NODE_IMAGE=node:20-alpine
ARG DEBIAN_IMAGE=debian:bookworm-slim

# -----------------------------------------------------------------------------
# stage 1a：前端（Vite）—— 注入 BUILD_ID 与 /api/v1 基地址
# -----------------------------------------------------------------------------
FROM ${NODE_IMAGE} AS web-build
WORKDIR /src/web

ARG BUILD_ID=dev-local
ENV VITE_BUILD_ID=${BUILD_ID} \
    VITE_API_BASE=/api/v1 \
    CI=true

COPY web/package.json web/package-lock.json ./
RUN npm ci --no-audit --no-fund

COPY web/ ./
# 产物里必须真的带上 BUILD_ID，否则前后端无法比对（DEP-B42）
RUN npm run build \
 && test -f dist/index.html \
 && grep -rF "${BUILD_ID}" dist/assets/index-*.js >/dev/null

# -----------------------------------------------------------------------------
# stage 1b：预构建前端（离线兜底）—— 宿主已用同一 BUILD_ID 构建好的 dist/
# -----------------------------------------------------------------------------
FROM ${DEBIAN_IMAGE} AS web-prebuilt
COPY dist/ /web/

# -----------------------------------------------------------------------------
# stage 2：后端（C++ / g++ / cmake，产出 glibc ELF）
# -----------------------------------------------------------------------------
FROM ${DEBIAN_IMAGE} AS backend
ARG BUILD_ID=dev-local

RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential cmake ca-certificates \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY server/ ./server/

RUN cmake -S server -B /build \
      -DCMAKE_BUILD_TYPE=Release \
      -DAH_BUILD_ID="${BUILD_ID}" \
 && cmake --build /build --parallel "$(nproc)" \
 && strip /build/accepthub-server \
 && /build/accepthub-server --build-info | grep -F "${BUILD_ID}"

# -----------------------------------------------------------------------------
# stage 3：运行镜像公共层（debian/glibc + nginx + 后端 + 迁移脚本）
# -----------------------------------------------------------------------------
FROM ${DEBIAN_IMAGE} AS runtime

ARG VERSION=1.0.0
ARG BUILD_ID=dev-local

ENV AH_DB_DIR=/app/db \
    AH_BUILD_ID=${BUILD_ID} \
    AH_TOKEN_TTL_HOURS=720 \
    AH_INVITE="" \
    TZ=Asia/Shanghai

RUN apt-get update \
 && apt-get install -y --no-install-recommends nginx curl ca-certificates tzdata \
 && rm -rf /var/lib/apt/lists/* \
 && rm -f /etc/nginx/sites-enabled/default

WORKDIR /app

COPY --from=backend /build/accepthub-server /app/accepthub-server
COPY db/ /app/db/
COPY packaging/nginx-docker.conf /etc/nginx/nginx.conf
COPY packaging/docker-entrypoint.sh /usr/local/bin/docker-entrypoint.sh

RUN chmod +x /app/accepthub-server /usr/local/bin/docker-entrypoint.sh \
 && mkdir -p /data /var/log/nginx /var/lib/nginx \
 && /app/accepthub-server --build-info

VOLUME ["/data"]
EXPOSE 8080

LABEL org.opencontainers.image.title="AcceptanceHub" \
      org.opencontainers.image.version="${VERSION}" \
      org.opencontainers.image.description="AcceptanceHub 验收与体检控制台（nginx + 内置 sqlite 后端）" \
      org.accepthub.build_id="${BUILD_ID}"

# 走 nginx → 反代 → 后端，顺便验证了反代链路
HEALTHCHECK --interval=30s --timeout=5s --start-period=25s --retries=3 \
  CMD curl -fsS http://127.0.0.1:8080/api/v1/health || exit 1

ENTRYPOINT ["/usr/local/bin/docker-entrypoint.sh"]

# 标准路径：前端由 stage1a 构建
FROM runtime AS final-built
COPY --from=web-build /src/web/dist/ /app/web/
RUN test -f /app/web/index.html

# 离线路径：前端用宿主构建好的 dist/
FROM runtime AS final-prebuilt
COPY --from=web-prebuilt /web/ /app/web/
RUN test -f /app/web/index.html
