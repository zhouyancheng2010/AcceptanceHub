#!/usr/bin/env python3
"""媒体覆盖门禁：从验收工作簿 04 表读取 MED-01..12，不接受额外 JSON 基线。

用法：
  python scripts/check-media-matrix.py --report <cases.json>
  python scripts/check-media-matrix.py                 # 只检查工作簿矩阵是否已 PASS
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKBOOK_GLOB = "docs/企业项目验收工作簿_*.xlsx"


def load_matrix(workbook: Path):
    from openpyxl import load_workbook
    wb = load_workbook(workbook, data_only=False)
    ws = wb["04_测试与缺陷"]
    rows = []
    for row in ws.iter_rows(min_row=1, values_only=True):
        # V2: 04 表统一字段，MED ID 在“记录ID”列（B），状态在 J 列
        if row and len(row) > 9 and str(row[1] or "").startswith("MED-"):
            rows.append({"id": str(row[1]), "title": str(row[7] or ""), "expected": "", "matrix_status": str(row[9] or "")})
    return rows


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--report", default="", help="黑盒 cases.json；不传则只检查工作簿矩阵")
    ap.add_argument("--workbook", default="")
    ap.add_argument("--backend-sha", default="")
    args = ap.parse_args()

    if args.workbook:
        wb_path = Path(args.workbook)
    else:
        found = sorted((ROOT / "docs").glob("企业项目验收工作簿_*.xlsx"))
        wb_path = found[0] if len(found) == 1 else None
    if wb_path is None:
        print("MEDIA GATE FAILED: docs/ 下必须只有一份 企业项目验收工作簿_*.xlsx")
        return 1
    matrix = load_matrix(wb_path)
    if len(matrix) < 12:
        print(f"MEDIA GATE FAILED: workbook matrix only {len(matrix)} MED rows")
        return 1

    if not args.report:
        bad = [m for m in matrix if m["matrix_status"].upper() != "PASS"]
        if bad:
            print("MEDIA GATE FAILED: workbook MED rows not PASS")
            for m in bad:
                print(f" - {m['id']} {m['title']} status={m['matrix_status']}")
            return 1
        print(f"MEDIA GATE PASSED: {len(matrix)}/{len(matrix)}")
        return 0

    data = json.loads(Path(args.report).read_text(encoding="utf-8"))
    meta, cases = (data, data) if isinstance(data, list) else (data, data.get("cases") or data.get("items") or [])
    by_id = {str(c.get("id", "")): c for c in cases if isinstance(c, dict)}
    errors = []
    if args.backend_sha:
        claimed = str(meta.get("backend_sha256") or meta.get("backend_sha") or (meta.get("environment") or {}).get("backend_sha256") or "") if isinstance(meta, dict) else ""
        if claimed and claimed.lower() != args.backend_sha.lower():
            errors.append(f"STALE: report backend_sha={claimed} != candidate={args.backend_sha}")

    for m in matrix:
        cid = m["id"]
        c = by_id.get(cid)
        if not c:
            errors.append(f"MISSING {cid} {m['title']}")
            continue
        status = str(c.get("status") or c.get("result") or "").upper()
        if status != "PASS":
            errors.append(f"NOT_PASS {cid} status={status or 'EMPTY'} {m['title']}")
        if not (c.get("evidence") or c.get("screenshots") or c.get("actual")):
            errors.append(f"NO_EVIDENCE {cid} {m['title']}")

    if errors:
        print("MEDIA GATE FAILED")
        for e in errors:
            print(" -", e)
        return 1
    print(f"MEDIA GATE PASSED: {len(matrix)}/{len(matrix)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
