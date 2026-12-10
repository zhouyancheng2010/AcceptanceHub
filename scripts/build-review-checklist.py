#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""编译「评审清单」（八维度 × 视角 × 生命周期）并做硬校验。

来源：docs/评审清单_V1.0.csv（唯一真源）
产出：web/src/data/review-checklist.json

校验（任何一条不过即 FAILED）：
  1 八个维度必须齐全：人 / 时间 / 数据 / 环境 / 攻击 / 代码 / 运维 / 商业
  2 每个维度 ≥6 条
  3 必填字段非空：维度/视角/问题/正常情况/异常情况/谁受影响/判据/证据要求/级别
  4 级别只能是 P0/P1
  5 P0 占比 ≤ 80%（防止“什么都算 P0”）
  6 评审ID 形如 RV-001 且连续
  7 「谁受影响」不能写“无”（受影响者缺失等于没想清楚）
用法：
  python scripts/build-review-checklist.py
  python scripts/build-review-checklist.py --check
"""
import argparse
import csv
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "docs" / "评审清单_V1.0.csv"
OUT = ROOT / "web" / "src" / "data" / "review-checklist.json"

DIMENSIONS = ["人", "时间", "数据", "环境", "攻击", "代码", "运维", "商业"]
REQUIRED = ["维度", "视角", "阶段", "问题", "正常情况", "异常情况", "谁受影响", "判据", "证据要求", "级别"]
LEVELS = {"P0", "P1"}
MIN_PER_DIM = 6
MAX_P0_RATIO = 0.80


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="只校验，不写 JSON")
    args = ap.parse_args()

    if not SRC.exists():
        print(f"REVIEW CHECKLIST FAILED: 找不到 {SRC.relative_to(ROOT).as_posix()}")
        return 1

    rows = list(csv.DictReader(SRC.open(encoding="utf-8-sig", newline="")))
    errors = []

    # 1/2 维度齐全且数量够
    by_dim = {}
    for r in rows:
        by_dim.setdefault(r.get("维度", "").strip(), []).append(r)
    for d in DIMENSIONS:
        n = len(by_dim.get(d, []))
        if n == 0:
            errors.append(f"缺维度：{d}")
        elif n < MIN_PER_DIM:
            errors.append(f"维度「{d}」只有 {n} 条，要求 ≥{MIN_PER_DIM}")
    for d in by_dim:
        if d not in DIMENSIONS:
            errors.append(f"未知维度：{d}（允许：{'/'.join(DIMENSIONS)}）")

    # 3 必填
    for i, r in enumerate(rows, 2):
        for k in REQUIRED:
            if not str(r.get(k, "")).strip():
                errors.append(f"第 {i} 行缺字段：{k}")

    # 4 级别
    for i, r in enumerate(rows, 2):
        lv = r.get("级别", "").strip()
        if lv not in LEVELS:
            errors.append(f"第 {i} 行级别非法：{lv}（只能是 P0/P1）")

    # 5 P0 占比
    p0 = sum(1 for r in rows if r.get("级别", "").strip() == "P0")
    ratio = p0 / len(rows) if rows else 0
    if ratio > MAX_P0_RATIO:
        errors.append(f"P0 占比 {ratio:.0%} 超过 {MAX_P0_RATIO:.0%}（{p0}/{len(rows)}），请下调")

    # 6 ID 连续
    for i, r in enumerate(rows, 1):
        want = f"RV-{i:03d}"
        if r.get("评审ID") != want:
            errors.append(f"第 {i} 行评审ID 应为 {want}，实际 {r.get('评审ID')}")

    # 7 受影响者
    for i, r in enumerate(rows, 2):
        who = str(r.get("谁受影响", "")).strip()
        if who in ("无", "-", "—", "n/a", "N/A"):
            errors.append(f"第 {i} 行「谁受影响」不能写 {who}")

    if errors:
        print(f"REVIEW CHECKLIST FAILED: {len(errors)} 处")
        for e in errors[:20]:
            print("  -", e)
        return 1

    print(f"维度 {len(DIMENSIONS)} 个 · 条目 {len(rows)} 条 · P0 {p0} ({ratio:.0%})")
    for d in DIMENSIONS:
        print(f"  {d:<4} {len(by_dim.get(d, [])):>2} 条")
    if args.check:
        print("REVIEW CHECKLIST PASSED")
        return 0

    items = []
    for r in rows:
        items.append({
            "id": r["评审ID"],
            "dimension": r["维度"].strip(),
            "role": r["视角"].strip(),
            "stage": r["阶段"].strip(),
            "question": r["问题"].strip(),
            "normal": r["正常情况"].strip(),
            "abnormal": r["异常情况"].strip(),
            "affected": r["谁受影响"].strip(),
            "judge": r["判据"].strip(),
            "evidence": r["证据要求"].strip(),
            "level": r["级别"].strip(),
        })

    payload = {
        "version": "1.0.0",
        "source": "docs/评审清单_V1.0.csv",
        "dimensions": DIMENSIONS,
        "items": items,
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(payload, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"已写入 {OUT.relative_to(ROOT).as_posix()}（{OUT.stat().st_size / 1024:.0f} KB）")
    print("REVIEW CHECKLIST BUILD PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
