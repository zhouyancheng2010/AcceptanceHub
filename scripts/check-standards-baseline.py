#!/usr/bin/env python3
"""两点强制基线校验（只依赖两份交付文件）。

1. docs/企业级开发标准_*.md：版本/日期/结构；
2. docs/企业项目验收工作簿_*.xlsx：
   - 文档版本 V1.0.0
   - 01-06 表存在
   - 媒体矩阵 04 可读

不依赖 lock/json 附件；两份文件本身就是基线。
"""
import argparse
import hashlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STANDARD_GLOB = "docs/企业级开发标准_*.md"
WORKBOOK_GLOB = "docs/企业项目验收工作簿_*.xlsx"


def sha(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for c in iter(lambda: f.read(1024 * 1024), b""):
            h.update(c)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--standard", default="")
    ap.add_argument("--workbook", default="")
    args = ap.parse_args()
    if args.standard:
        std = Path(args.standard)
    else:
        found_std = sorted((ROOT / "docs").glob("企业级开发标准_*.md"))
        std = found_std[0] if len(found_std) == 1 else Path("")
    if args.workbook:
        wb_path = Path(args.workbook)
    else:
        found = sorted((ROOT / "docs").glob("企业项目验收工作簿_*.xlsx"))
        wb_path = found[0] if len(found) == 1 else None
    errors = []

    if str(std) == "" or not std.exists():
        errors.append(f"缺失标准（docs 下必须只有一份 企业级开发标准_*.md）: {std}")
    else:
        text = std.read_text(encoding="utf-8")
        if "## 2. 功能与 UI 设计" not in text:
            errors.append("标准缺少功能与 UI 设计章节")
        if "## 5. 测试与验收" not in text:
            errors.append("标准缺少测试与验收章节")
        if "第二部分 规范条款库" not in text:
            errors.append("标准缺少规范条款库")
        if "版本：1.0.0" not in text:
            errors.append("标准版本不是 1.0.0")
        if "2026-12-07" not in text[:600]:
            errors.append("标准缺少 2026-12-07 更新日期")

    if wb_path is None or not wb_path.exists():
        errors.append(f"缺失工作簿: {wb_path}")
    else:
        try:
            from openpyxl import load_workbook
            wb = load_workbook(wb_path, data_only=False)
            for req in ("01_功能与UI完整性","02_技术基线","03_验收与追溯","04_测试与缺陷","05_发布门禁","06_交付物"):
                if req not in wb.sheetnames:
                    errors.append(f"工作簿缺少 {req}")
            overview = wb["00_总览与看板"]
            if str(overview["A3"].value or "") != "文档版本":
                errors.append("工作簿 00!A3 不是“文档版本”")
            if str(overview["B3"].value or "") != "V1.0.0":
                errors.append("工作簿文档版本不是 V1.0.0")
            ver = str(overview["B6"].value or overview["B4"].value or "").strip()
            if not ver:
                errors.append("工作簿 00 表缺少交付版本")
            # 项目特定缺陷/门禁记录由 04 表媒体门禁和项目流程检查；
            # 通用标准校验不写死某个项目的 BUG 编号。
        except Exception as e:
            errors.append(f"工作簿读取失败: {e}")

    if errors:
        print("STANDARDS BASELINE FAILED")
        for e in errors:
            print(" -", e)
        return 1
    print("STANDARDS BASELINE PASSED")
    print("standard_sha256 =", sha(std))
    print("workbook_sha256 =", sha(wb_path))
    return 0


if __name__ == "__main__":
    sys.exit(main())

