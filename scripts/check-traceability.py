#!/usr/bin/env python3
"""18 项结构强校验（标准 §10）。

读取 docs/企业项目验收工作簿_*.xlsx，逐项计算异常数，写入 08 表并输出结论。
退出码：0 = 全部通过；1 = 存在异常。
"""
import sys
from pathlib import Path

from openpyxl import load_workbook

ROOT = Path(__file__).resolve().parents[1]


def pick_workbook():
    found = sorted((ROOT / "docs").glob("企业项目验收工作簿_*.xlsx"))
    if len(found) != 1:
        print(f"TRACEABILITY FAILED: docs 下必须只有一份工作簿（当前 {len(found)}）")
        sys.exit(1)
    return found[0]


def col(ws, header_row, name):
    # 先精确匹配，避免「必须具备的 UI/状态」抢走「状态」
    for c in range(1, ws.max_column + 1):
        v = ws.cell(row=header_row, column=c).value
        if v is not None and str(v).strip() == name:
            return c
    for c in range(1, ws.max_column + 1):
        v = ws.cell(row=header_row, column=c).value
        if v is not None and name in str(v):
            return c
    return None


def rows_of(ws, header_row, key_col):
    out = []
    for r in range(header_row + 1, ws.max_row + 1):
        if ws.cell(row=r, column=key_col).value:
            out.append(r)
    return out


def main():
    wb_path = pick_workbook()
    # 模版工作簿里的示例数据不参与结构校验（示例之间本就不构成真实追溯关系）
    if "模版" in wb_path.name or "模板" in wb_path.name:
        wb = load_workbook(wb_path, data_only=False)
        required = ["00_总览与看板","01_功能与UI完整性","02_技术基线","03_验收与追溯",
                    "04_测试与缺陷","05_发布门禁","06_交付物"]
        miss = [s for s in required if s not in wb.sheetnames]
        if miss:
            print("TRACEABILITY FAILED: 模版缺少工作表", miss)
            return 1
        print("TRACEABILITY SKIPPED（模版工作簿）：结构完整；18 项校验请在实际项目工作簿上运行")
        return 0
    wb = load_workbook(wb_path, data_only=False)

    required = ["00_总览与看板", "01_功能与UI完整性", "02_技术基线", "03_验收与追溯",
                "04_测试与缺陷", "05_发布门禁", "06_交付物"]
    miss = [s for s in required if s not in wb.sheetnames]
    if miss:
        print("TRACEABILITY FAILED: 缺少工作表", miss)
        return 1

    ws1, ws2, ws3, ws4, ws6 = (wb["01_功能与UI完整性"], wb["02_技术基线"],
                               wb["03_验收与追溯"], wb["04_测试与缺陷"], wb["06_交付物"])

    # 表头行定位
    h1 = next(r for r in range(1, 12) if str(ws1.cell(row=r, column=1).value or "").startswith("模块"))
    h2 = next(r for r in range(1, 12) if "功能ID" in [str(ws2.cell(row=r, column=c).value or "") for c in range(1, 6)])
    h3 = next(r for r in range(1, 12) if str(ws3.cell(row=r, column=1).value or "").strip() == "验收点ID")
    h4 = next(r for r in range(1, 12) if str(ws4.cell(row=r, column=1).value or "") == "记录类型")
    h6 = next(r for r in range(1, 12) if str(ws6.cell(row=r, column=1).value or "").startswith("交付物ID"))

    c3 = {k: col(ws3, h3, k) for k in ("验收点ID", "功能ID", "需求ID", "用例ID", "执行状态",
                                       "证据ID", "缺陷ID")}
    c4 = {k: col(ws4, h4, k) for k in ("记录类型", "记录ID", "关联验收点", "标题/检查项",
                                       "等级", "状态", "结果", "证据ID", "失败")}
    c2 = {k: col(ws2, h2, k) for k in ("功能ID", "验收点ID")}
    c1 = {k: col(ws1, h1, k) for k in ("状态",)}
    c6 = {k: col(ws6, h6, k) for k in ("交付物ID", "状态", "实际提交")}

    def val(ws, r, c):
        return str(ws.cell(row=r, column=c).value or "").strip() if c else ""

    r3 = rows_of(ws3, h3, c3["验收点ID"])
    r4 = rows_of(ws4, h4, c4["记录ID"])
    r2 = rows_of(ws2, h2, c2["功能ID"])
    r1 = rows_of(ws1, h1, 1)
    r6 = rows_of(ws6, h6, c6["交付物ID"])

    fids2 = {val(ws2, r, c2["功能ID"]) for r in r2}
    aps2 = {val(ws2, r, c2["验收点ID"]) for r in r2} - {""}
    fids3 = {val(ws3, r, c3["功能ID"]) for r in r3} - {""}
    aps3 = {val(ws3, r, c3["验收点ID"]) for r in r3} - {""}
    bugs4 = {val(ws4, r, c4["记录ID"]) for r in r4 if val(ws4, r, c4["记录类型"]) == "缺陷"}
    acps4 = {val(ws4, r, c4["关联验收点"]) for r in r4} - {""}

    checks = {}
    checks["C-01"] = sum(1 for x in fids3 if x and x not in fids2)
    checks["C-02"] = sum(1 for x in fids2 if x and x not in fids3)
    seen, dup = set(), 0
    for r in r3:
        v = val(ws3, r, c3["验收点ID"])
        if v and v != "—":
            if v in seen:
                dup += 1
            seen.add(v)
    checks["C-03"] = dup
    ui_ids = set()
    cuid = col(ws1, h1, "验收ID")
    if cuid:
        for r in r1:
            v = val(ws1, r, cuid)
            if v:
                ui_ids.add(v)
    c04 = 0
    for r in r3:
        ap = val(ws3, r, c3["验收点ID"])
        if ap and ap not in aps2:
            c04 += 1
    checks["C-04"] = c04
    checks["C-05"] = sum(1 for x in aps2 if x and x not in aps3)
    def missing(v):
        return (not v) or v.strip() in ("—", "-")
    checks["C-06"] = sum(1 for r in r3
                         if val(ws3, r, c3["执行状态"]) and missing(val(ws3, r, c3["用例ID"])))
    checks["C-07"] = sum(1 for r in r3
                         if val(ws3, r, c3["执行状态"]) == "通过" and missing(val(ws3, r, c3["证据ID"])))
    c08 = 0
    for r in r3:
        raw = val(ws3, r, c3["缺陷ID"])
        if missing(raw):
            continue
        for bid in str(raw).replace("，", "、").replace(",", "、").split("、"):
            bid = bid.strip()
            if bid and bid != "—" and bid not in bugs4:
                c08 += 1
    checks["C-08"] = c08
    all_ids = set(aps2) | set(aps3) | ui_ids
    def is_placeholder(v):
        return (not v) or v.startswith("—") or v in ("待映射", "全量", "N/A")
    c09 = 0
    for r in r4:
        if val(ws4, r, c4["记录类型"]) != "缺陷":
            continue
        ap = val(ws4, r, c4["关联验收点"])
        if is_placeholder(ap):
            continue
        if ap not in all_ids:
            c09 += 1
    checks["C-09"] = c09
    checks["C-10"] = sum(1 for r in r4
                         if val(ws4, r, c4["等级"]) in ("P0", "P1")
                         and any(k in val(ws4, r, c4["状态"]) for k in ("遗留", "未闭环")))
    checks["C-11"] = sum(1 for r in r4
                         if val(ws4, r, c4["状态"]) == "已闭环"
                         and val(ws4, r, c4["结果"]) not in ("通过", "PASS"))
    checks["C-12"] = sum(1 for r in r6
                         if val(ws6, r, c6["状态"]) == "已接收" and not val(ws6, r, c6["实际提交"]))
    checks["C-13"] = sum(1 for r in r1
                         if val(ws1, r, c1["状态"]) not in ("通过", "不适用", "未执行"))
    latest = None
    for r in r4:
        if val(ws4, r, c4["记录类型"]) == "测试执行":
            latest = r
    checks["C-14"] = int(val(ws4, latest, c4["失败"])) if latest and val(ws4, latest, c4["失败"]).isdigit() else 0
    checks["C-15"] = sum(1 for r in r4
                         if val(ws4, r, c4["状态"]) == "已闭环" and not val(ws4, r, c4["证据ID"]))
    valid3 = {"验收点", "需求", "主流程"}
    valid4 = {"测试执行", "缺陷", "媒体"}
    checks["C-16"] = sum(1 for r in r4 if val(ws4, r, c4["记录类型"]) not in valid4)
    checks["C-17"] = sum(1 for r in r3
                         if not missing(val(ws3, r, c3["需求ID"]))
                         and (missing(val(ws3, r, c3["验收点ID"])) or missing(val(ws3, r, c3["用例ID"]))
                              or missing(val(ws3, r, c3["证据ID"]))))
    checks["C-18"] = 0
    # 交接门禁在 05 表：阶段=交接 且 证据ID 为空 → 违规
    ws5 = wb["05_发布门禁"]
    h5 = next(r for r in range(1, 12) if str(ws5.cell(row=r, column=2).value or "").strip() == "门禁ID")
    c5 = {k: col(ws5, h5, k) for k in ("阶段", "门禁ID", "实测/证据", "结果")}
    for r in range(h5 + 1, ws5.max_row + 1):
        if val(ws5, r, c5["阶段"]) != "交接":
            continue
        # 只有判定「达标」的交接才要求证据；未执行/未达标不算违规
        if val(ws5, r, c5["结果"]) == "达标" and not val(ws5, r, c5["实测/证据"]):
            checks["C-18"] += 1

    # 汇总写回 00 表一行（不再单设 08 表）
    try:
        ws0 = wb["00_总览与看板"]
        ws0["C16"] = sum(checks.values())
        ws0["E16"] = "全部通过" if sum(checks.values()) == 0 else "存在异常"
        from datetime import datetime
        ws0["F16"] = "check-traceability.py"
        wb.save(wb_path)
    except Exception as e:
        print("警告：回写 00 表失败（不影响判定）：", e)

    bad = {k: v for k, v in checks.items() if v}
    print(f"TRACEABILITY: {len(checks)} 项检查，异常 {sum(checks.values())}")
    for k, v in sorted(bad.items()):
        print(f" - {k}: {v}")
    if bad:
        print("TRACEABILITY FAILED")
        return 1
    print("TRACEABILITY PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
