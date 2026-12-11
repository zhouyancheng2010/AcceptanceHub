#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""确定性 ZIP：同样的输入目录 → 同样的字节（可复现构建）。

为什么需要：PowerShell 的 Compress-Archive 会写入文件时间戳与不确定的顺序，
同一 BUILD_ID、同样大小，三次构建得到三个不同 SHA256（实测 efbeac04→d0ed6b87→386fb569），
客户拿清单一对就"不一致"，也无法证明产物没被改过。

做法（与 reproducible-builds 的常用约定一致）：
  - 条目按相对路径排序
  - 所有条目固定修改时间 1980-01-01 00:00:00
  - 固定压缩算法与级别（deflate，level 9）
  - 不写额外字段（extra/comment 全空），权限位固定
  - 只使用 ASCII 安全的外部属性，避免平台差异

用法：
  python scripts/zip-deterministic.py --src <目录> --out <zip 路径>
  python scripts/zip-deterministic.py --src <目录> --out a.zip --print-sha
"""
import argparse
import hashlib
import os
import sys
import zipfile
from pathlib import Path

FIXED_DT = (1980, 1, 1, 0, 0, 0)


def add_dir(zf: zipfile.ZipFile, root: Path, files: list):
    for rel in files:
        src = root / rel
        # 目录项也固定时间，避免某些解压器差异
        info = zipfile.ZipInfo(str(rel).replace("\\", "/"), date_time=FIXED_DT)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16  # 固定权限：rw-r--r--
        info.create_system = 0
        info.extra = b""
        info.comment = b""
        with src.open("rb") as f:
            data = f.read()
        zf.writestr(info, data)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--print-sha", action="store_true")
    args = ap.parse_args()

    src = Path(args.src)
    out = Path(args.out)
    if not src.is_dir():
        print(f"FAILED: 源目录不存在 {src}")
        return 1

    files = sorted(
        str(p.relative_to(src)).replace("\\", "/")
        for p in src.rglob("*")
        if p.is_file()
    )
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()

    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        add_dir(zf, src, files)

    data = out.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    print(f"{out}  {len(files)} 个文件  {len(data):,} B  sha256={sha}")
    if args.print_sha:
        print(sha)
    return 0


if __name__ == "__main__":
    sys.exit(main())
