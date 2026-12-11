#!/bin/sh
# 修复 WSL 里的 docker：以「单实例 + 双 socket」方式启动 dockerd
#   原因：deb 的 docker.service 已经带了 -H unix://...，再在 daemon.json 里写 hosts 会冲突
#   （"the following directives are specified both as a flag and in the configuration file: hosts"）
set -e

echo "=== 1) 写入镜像加速（只写 registry-mirrors，绝不写 hosts）==="
# 注意：daemon.json 里写 hosts 会与 service/dockerd 的 -H 参数冲突导致起不来（已实测）
sudo -n mkdir -p /etc/docker
sudo -n sh -c 'cat > /etc/docker/daemon.json <<EOF
{
  "registry-mirrors": ["https://docker.m.daocloud.io", "https://dockerproxy.com"]
}
EOF'
sudo -n cat /etc/docker/daemon.json

echo "=== 2) 停掉可能存在的实例 ==="
sudo -n service docker stop >/dev/null 2>&1 || true
sudo -n pkill -f dockerd >/dev/null 2>&1 || true
sleep 2

echo "=== 3) 单实例启动（unix socket + tcp 127.0.0.1:2375）==="
sudo -n sh -c 'nohup dockerd -H unix:///var/run/docker.sock -H tcp://127.0.0.1:2375 >/var/log/dockerd-tcp.log 2>&1 &'
for i in $(seq 1 20); do
  sleep 1
  if curl -s --max-time 1 http://127.0.0.1:2375/_ping >/dev/null 2>&1; then break; fi
done

echo "=== 4) 验证 ==="
echo -n "tcp ping: "; curl -s http://127.0.0.1:2375/_ping || echo "(失败)"
echo
echo -n "unix socket: "; sudo -n docker info --format '{{.ServerVersion}} / {{.OperatingSystem}}' 2>&1 | head -1
echo "监听端口："
sudo -n ss -lntp 2>/dev/null | grep -E ':2375|docker.sock' || true

echo "=== 5) 失败时看日志 ==="
if ! curl -s --max-time 1 http://127.0.0.1:2375/_ping >/dev/null 2>&1; then
  sudo -n tail -20 /var/log/dockerd-tcp.log || true
fi
