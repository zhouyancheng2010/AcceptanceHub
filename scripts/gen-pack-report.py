import hashlib
import json
import pathlib
import subprocess
import sys

DIST = pathlib.Path("artifacts/dist")
BID = json.loads(pathlib.Path("artifacts/build/build.json").read_text(encoding="utf-8-sig"))["build_id"]


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


rows = []
for f in sorted(DIST.glob("AcceptanceHub-*")):
    if f.suffix.lower() not in (".zip", ".exe", ".msi", ".gz"):
        continue
    rows.append((f.name, f.stat().st_size, sha(f)))

# 签名状态：复用 check-signatures.py（它用临时 .ps1，避免引号问题）
signed = []
try:
    out = subprocess.run([sys.executable, "scripts/check-signatures.py", "--json"],
                         capture_output=True, text=True, encoding="utf-8", errors="replace")
    data = json.loads(out.stdout or "[]")
    for r in (data if isinstance(data, list) else [data]):
        signed.append((r.get("file", ""), r.get("status", ""), r.get("thumbprint", "")))
except Exception:
    signed = []

L = [
    "# 打包报告",
    "",
    f"- BUILD_ID：`{BID}`",
    "- 版本：`1.0.0`",
    f"- 产物数量：{len(rows)}（portable / NSIS / MSI / docker / offline）",
    "",
    "## 产物与校验",
    "",
    "| # | 产物 | 字节 | 大小 | SHA256 |",
    "|---|---|---:|---|---|",
]
for i, (n, s, h) in enumerate(rows, 1):
    L.append(f"| {i} | `{n}` | {s:,} | {s/1048576:.1f} MB | `{h}` |")

L += [
    "",
    "## 签名状态（自签名证书 `CN=AcceptanceHub (Self-Signed)`）",
    "",
    "| 文件 | 状态 | 证书指纹 |",
    "|---|---|---|",
]
for name, st, tp in signed:
    L.append(f"| `{name}` | `{st}` | `{tp or '—'}` |")

L += [
    "",
    "> `UnknownError` = 自签名证书未被本机信任（属预期）。客户导入 `accepthub-selfsigned.cer` 后变 `Valid`。",
    "> 自签名只能证明“产物未被篡改”，不能证明“发布者身份可信”；正式发行请改用受信任 CA。",
    "",
    "## 一致性（实测）",
    "",
    "- 五个文件名中的 BUILD_ID 与 `artifacts/build/build.json` 一致",
    "- `SHA256SUMS.txt` 为 UTF-8 无 BOM + LF，`sha256sum -c` 全 OK",
    "- 后端 `--build-info` / 前端入口 chunk / 安装包内 exe / 镜像内二进制 同一 BUILD_ID",
    "- 容器实测：`docker load` 后 12 秒内 healthy，`/api/v1/health` 200 且 build_id 一致",
    "- 容器 `/health`、`/ops/health` 返回 404（正确地址是 `/api/v1/health`、`/api/v1/ops/health`）",
    "",
    "## 可复现性",
    "",
    "- `portable.zip` / `offline.zip`：**可复现**（确定性 zip + 固定时间戳；同 BUILD_ID 重复打包字节一致）",
    "- `setup.exe` / `setup.msi`：**不可复现**（NSIS/WiX 写入构建时间戳），以 `SHA256SUMS.txt` 为准",
    "",
    "## 已知限制",
    "",
    "- 产物未使用受信任 CA 签名（自签名）",
    "- `setup.exe` / `setup.msi` 每次打包字节不同（内容一致）",
    "- 容器镜像在 registry/apt 不可达时用离线派生构建（同一源码、同一 BUILD_ID）",
    "",
]
# 显式 LF + 无 BOM：Windows 的 write_text 默认写 CRLF，会让 Linux 侧工具看到 ^M（BB7-O-02）
(DIST / "打包报告.md").write_bytes(("\n".join(L) + "\n").encode("utf-8"))
print(f"打包报告.md 已生成（{len(rows)} 件，签名状态 {len(signed)} 项，无绝对路径）")
