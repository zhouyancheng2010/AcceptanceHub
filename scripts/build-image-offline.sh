#!/bin/sh
# 离线派生容器镜像：基于同一仓库已存在的旧镜像（含 nginx + debian 运行时），
# 只替换「后端二进制」与「前端 dist」。适用于 registry 不可达 / apt 源被墙的环境。
#   前置：scripts/build-server-linux.sh 已产出 Linux 二进制；web/dist 为同一 BUILD_ID
set -e
cd "/mnt/i/安装包/软件程序/1-临时程序/AcceptanceHub"
BID="$1"
BASE="${2:-accepthub:b88d78f-20261211-1007}"

CTX="artifacts/packaging/derived-context"
rm -rf "$CTX"
mkdir -p "$CTX"
cp -r web/dist "$CTX/dist"
cp artifacts/packaging/linux-bin/accepthub-server "$CTX/accepthub-server"

cat > "$CTX/Dockerfile" <<EOF
FROM $BASE
ARG BUILD_ID=$BID
# 清掉旧前端产物再拷新的，避免新旧 chunk 混在一起
RUN rm -rf /app/web && mkdir -p /app/web
COPY dist/ /app/web/
COPY accepthub-server /app/accepthub-server
RUN chmod +x /app/accepthub-server
ENV AH_BUILD_ID=\${BUILD_ID}
EOF

echo "== 派生上下文 =="
ls "$CTX"
echo "== 构建 =="
DOCKER_BUILDKIT=0 docker build -f "$CTX/Dockerfile" --build-arg BUILD_ID="$BID" -t "accepthub:$BID" "$CTX" 2>&1 | tail -8
echo "== 结果 =="
docker images --format '{{.Repository}}:{{.Tag}} {{.ID}} {{.Size}}' | grep "accepthub:$BID" || echo "镜像未生成"
