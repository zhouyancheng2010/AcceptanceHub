#!/bin/sh
set -e
# 用脚本自身位置推导仓库根（禁止写死 /mnt/... 或盘符，见 AGENTS.md 2026-12-08）
cd "$(dirname "$0")/.."
BID=$(sed -n 's/.*"build_id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' artifacts/build/build.json | head -1)
echo "BUILD_ID=$BID"

echo "== 1) 起容器 =="
docker rm -f ahrel >/dev/null 2>&1 || true
docker run -d --name ahrel -p 18097:8080 -e AH_INVITE=AHREL -e AH_ALLOW_ENV_INVITE=1 "accepthub:$BID" >/dev/null
ok=0
for i in $(seq 1 20); do
  sleep 2
  code=$(curl -s -o /dev/null -w '%{http_code}' http://127.0.0.1:18097/api/v1/health || true)
  if [ "$code" = "200" ]; then ok=1; echo "  health 200（第 $((i*2)) 秒）"; break; fi
done
[ "$ok" = "1" ] || { echo "  容器未就绪"; docker logs ahrel 2>&1 | tail -10; exit 1; }

echo "== 2) health 正文 =="
curl -s http://127.0.0.1:18097/api/v1/health
echo

echo "== 3) F-01 入口参数 =="
docker run --rm "accepthub:$BID" sh -c "ls /app" | tr '\n' ' '
echo

echo "== 4) 容器内建号（验证数据卷可写）=="
curl -s -X POST http://127.0.0.1:18097/api/v1/auth/register \
  -H 'Content-Type: application/json' \
  -d '{"name":"rel_probe","pass":"Rel@123456","invite":"AHREL"}' | head -c 160
echo

echo "== 5) 导出 tar.gz =="
docker rm -f ahrel >/dev/null 2>&1 || true
cd artifacts/dist
docker save "accepthub:$BID" | gzip -6 > "AcceptanceHub-1.0.0-$BID-docker.tar.gz"
ls -l "AcceptanceHub-1.0.0-$BID-docker.tar.gz"
