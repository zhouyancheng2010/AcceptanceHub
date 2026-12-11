#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""按 artifacts/dist 的真实文件重写交付文档 §0（当前交付物）。

为什么要自动生成：手工维护的 §0 一旦落后于产物，客户按文档核对哈希就会对不上
（WB4-F01 / WB5-CHK-05 都是这一类）。这里让文档跟着文件走。
"""
import hashlib
import json
import pathlib
import re
import sys

DIST = pathlib.Path("artifacts/dist")
DOC = pathlib.Path("docs/交付_安装包与部署_V1.0.md")
BUILD_JSON = pathlib.Path("artifacts/build/build.json")


def main() -> int:
    if not BUILD_JSON.exists():
        print("FAILED: 缺少 artifacts/build/build.json")
        return 1
    bid = json.loads(BUILD_JSON.read_text(encoding="utf-8-sig"))["build_id"]

    rows = []
    for f in sorted(DIST.glob("AcceptanceHub-*")):
        if f.suffix.lower() not in (".zip", ".exe", ".msi", ".gz"):
            continue
        rows.append((f.name, f.stat().st_size, hashlib.sha256(f.read_bytes()).hexdigest()))
    if not rows:
        print("FAILED: dist 下没有产物")
        return 1

    table = "\n".join(f"| `{n}` | {s:,} | {s/1048576:.1f} MB | `{h}` |" for n, s, h in rows)

    sec = f"""## 0. 当前交付物（**以此为准**，{bid}）

> 本节由 `scripts/update-delivery-doc.py` 按 `artifacts/dist` 的真实文件生成，
> 与 `SHA256SUMS.txt` 逐条一致；文档其它章节的旧表格仅供参考。

| 产物 | 字节 | 大小 | SHA256 |
|---|---:|---|---|
{table}

**校验方式（Linux / NAS）**：

```bash
cd 交付目录
sha256sum -c SHA256SUMS.txt      # 期望全部 OK（清单 UTF-8 无 BOM + LF）
```

**校验方式（Windows）**：

```powershell
Get-FileHash <文件> -Algorithm SHA256   # 与 SHA256SUMS.txt 比对
```

### 代码签名（本批为自签名）

本批产物使用**自签名证书** `CN=AcceptanceHub (Self-Signed)` 签名（`accepthub-server.exe`、`setup.exe`、`setup.msi`）。
影响：

- **能证明产物自签名后未被篡改**（签名覆盖整个文件字节）
- **不能**证明发布者身份可信；客户机器默认不信任该证书，仍会提示"未知发布者"
- 客户若要消除提示，导入 `accepthub-selfsigned.cer` 到「受信任的根证书颁发机构」即可

> 正式对外发行请换用受信任 CA 的代码签名证书（OV/EV）；签名后必须重新生成 `SHA256SUMS.txt`。

### Docker 镜像的加载与运行

```bash
docker load -i AcceptanceHub-1.0.0-{bid}-docker.tar.gz
docker run -d --name accepthub -p 8080:8080 \\
  -e AH_INVITE=<一次性邀请码> -e AH_ALLOW_ENV_INVITE=0 \\
  -v accepthub_data:/data accepthub:{bid}
curl -fsS http://127.0.0.1:8080/api/v1/health   # build_id 必须与上表一致
```

> 容器两种用法（实测）：不带参数 → 启动服务（约 2 秒 healthy）；
> 带参数 → 直接执行该命令（`docker run --rm IMAGE sh -c "ls /app"` → `accepthub-server db web`）。

### 五种形态一览

| 形态 | 文件 | 适用 | 数据位置 |
|---|---|---|---|
| 免安装 | `…-portable.zip` | 个人/演示 | 解压目录下 `data/` |
| 安装器 | `…-setup.exe`（NSIS） | 单机用户 | `%LOCALAPPDATA%\\AcceptanceHub\\data` |
| 安装器 | `…-setup.msi` | 企业统一下发 | 同上（perUser） |
| 容器 | `…-docker.tar.gz` | NAS/服务器 | 卷 `/data` |
| 离线包 | `…-offline.zip` | 无网环境一次性交付 | 见包内 README |

### 可复现性（重要）

- **portable.zip / offline.zip 可复现**：同一 BUILD_ID 重复打包字节一致（确定性 zip + 固定时间戳）
- **setup.exe / setup.msi 不可复现**：NSIS / WiX 会写入构建时间戳，同 BUILD_ID 两次打包字节不同
  —— 因此**以 `SHA256SUMS.txt` 为准**，不要用"重打一次比哈希"来验证完整性
"""

    old = DOC.read_text(encoding="utf-8")
    m = re.search(r"## 0\. 当前交付物.*?(?=\n---\n|\n## 1[. ]|\Z)", old, re.S)
    if m:
        new = old[:m.start()] + sec + old[m.end():]
    else:
        idx = old.find("\n## ")
        new = (old[:idx] + "\n" + sec + old[idx:]) if idx != -1 else (old.rstrip() + "\n\n" + sec)

    DOC.write_text(new, encoding="utf-8")
    print(f"交付文档 §0 已更新：{len(rows)} 条产物，BUILD_ID={bid}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
