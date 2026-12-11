#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""为目录生成 SHA256SUMS.txt（相对路径、UTF-8 无 BOM、LF）。

为什么不用 PowerShell 生成：$env:TEMP 可能是 8.3 短路径（如 ADMINI~1），
而 Get-ChildItem 返回长路径，用字符串长度裁剪会错位
（实测生成 "d496/db/001_core.sql" 这种垃圾，包内 83 条全部“缺失”）。

用法：
  python scripts/make-sums.py --dir <目录> [--exclude SHA256SUMS.txt]
"""
import argparse
import hashlib
import sys
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", required=True)
    ap.add_argument("--out", default="")
    ap.add_argument("--exclude", default="SHA256SUMS.txt")
    args = ap.parse_args()

    root = Path(args.dir).resolve()
    if not root.is_dir():
        print(f"FAILED: 目录不存在 {root}")
        return 1
    out = Path(args.out) if args.out else (root / "SHA256SUMS.txt")

    lines = []
    for p in sorted(root.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(root).as_posix()
        if rel == args.exclude:
            continue
        h = hashlib.sha256(p.read_bytes()).hexdigest()
        lines.append(f"{h}  {rel}")

    out.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{out}  {len(lines)} 条（相对路径 / UTF-8 无 BOM / LF）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
