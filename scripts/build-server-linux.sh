#!/bin/sh
# 离线编译 Linux 版后端（不依赖 cmake / 不联网）
#   注意：third_party/sqlite3.c 是 C 代码，必须用 gcc -x c 单独编译成 .o，
#   否则用 g++ 直接编会因 C++ 语义报 "invalid use of incomplete type" 等错误。
set -e
# 用脚本自身位置推导仓库根（禁止写死 /mnt/... 或盘符，见 AGENTS.md 2026-12-08）
cd "$(dirname "$0")/.."
BID="$1"
OUT="${2:-artifacts/packaging/linux-bin/accepthub-server}"
OBJ_DIR="artifacts/packaging/linux-obj"
mkdir -p "$(dirname "$OUT")" "$OBJ_DIR"

echo "== 1) 编译 sqlite3.c（C）=="
gcc -x c -O2 -DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_JSON1 \
    -Iserver/third_party -c server/third_party/sqlite3.c -o "$OBJ_DIR/sqlite3.o"
echo "  ok: $OBJ_DIR/sqlite3.o"

echo "== 2) 编译服务端（C++，全量）=="
SRCS=$(ls server/*.cpp | tr '\n' ' ')
echo "  源文件数: $(echo $SRCS | wc -w)"
g++ -std=c++17 -O2 -pthread \
  -DAH_BUILD_ID="\"$BID\"" \
  -Iserver -Iserver/third_party \
  $SRCS "$OBJ_DIR/sqlite3.o" \
  -o "$OUT"

echo "== 3) 产物 =="
ls -l "$OUT"
file "$OUT" 2>/dev/null || true
"$OUT" --build-info
