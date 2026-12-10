#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 orders.json 渲染成人可读的工单（Markdown）+ 索引，供直接转发给开发 AI。

用法：
  python scripts/render-orders.py --project engrise
  python scripts/render-orders.py --project engrise --check   # 只校验不写文件
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REQUIRED = ["id", "title", "severity", "module", "assignee_role", "status",
            "reproduce", "actual", "expected", "acceptance", "evidence_required"]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--project", required=True)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    src = ROOT / "orders" / args.project / "orders.json"
    if not src.exists():
        print(f"RENDER FAILED: 找不到 {src.relative_to(ROOT).as_posix()}")
        return 1

    data = json.loads(src.read_text(encoding="utf-8"))
    orders = data.get("orders", [])

    errors = []
    seen = set()
    for i, o in enumerate(orders, 1):
        for k in REQUIRED:
            if k not in o or o[k] in (None, "", []):
                errors.append(f"第 {i} 条缺字段 {k}（{o.get('id', '?')}）")
        if o.get("id") in seen:
            errors.append(f"工单 ID 重复：{o.get('id')}")
        seen.add(o.get("id"))
        if o.get("severity") not in ("P0", "P1", "P2", "P3"):
            errors.append(f"{o.get('id')} 严重度非法：{o.get('severity')}")
        if not o.get("reproduce"):
            errors.append(f"{o.get('id')} 没有复现命令：不允许发单")

    p0 = sum(1 for o in orders if o["severity"] == "P0")
    p1 = sum(1 for o in orders if o["severity"] == "P1")
    print(f"{data.get('project')}：{len(orders)} 条工单｜P0 {p0} / P1 {p1}")
    if errors:
        print(f"校验失败 {len(errors)} 处：")
        for e in errors[:15]:
            print("  -", e)
        return 1
    if args.check:
        print("ORDERS CHECK PASSED")
        return 0

    out_dir = ROOT / "orders" / args.project
    index_lines = [
        f"# {data.get('project')} 整改工单",
        "",
        f"被测地址：`{data.get('base', '')}`　生成时间：{data.get('generated_at', '')}",
        f"生成方式：{data.get('generated_by', '')}",
        "",
        "## 怎么接单",
        "",
    ]
    for step in data.get("how_to_take", []):
        index_lines.append(f"- {step}")
    index_lines += ["", "## 工单列表", "", "| ID | 严重度 | 模块 | 标题 | 状态 |", "|---|---|---|---|---|"]
    for o in orders:
        index_lines.append(f"| [{o['id']}]({o['id']}.md) | {o['severity']} | {o['module']} | {o['title']} | {o['status']} |")

    (out_dir / "README.md").write_text("\n".join(index_lines) + "\n", encoding="utf-8")

    for o in orders:
        lines = [
            f"# {o['id']} {o['title']}",
            "",
            f"| 项 | 值 |",
            f"|---|---|",
            f"| 严重度 | **{o['severity']}** |",
            f"| 模块 | {o['module']} |",
            f"| 承接角色 | {o['assignee_role']} |",
            f"| 状态 | {o['status']} |",
            f"| 是否阻断 | {'是' if o.get('blocking') else '否'} |",
            "",
            "## 复现（先跑这个，失败输出就是你的起点证据）",
            "",
            "```bash",
        ]
        for c in o["reproduce"]:
            lines.append(c)
        lines += [
            "```",
            "",
            "## 实际（我方实测）",
            "",
            f"```text\n{o['actual']}\n```",
            "",
            "## 期望",
            "",
            f"{o['expected']}",
            "",
            "## 验收判据（全部满足才算修好）",
            "",
        ]
        for a in o["acceptance"]:
            lines.append(f"- [ ] {a}")
        lines += ["", "## 交单必须附的证据", ""]
        for e in o["evidence_required"]:
            lines.append(f"- {e}")
        if o.get("note"):
            lines += ["", "## 备注", "", o["note"]]
        if o.get("note_redacted"):
            lines += ["", "## 脱敏说明", "", o["note_redacted"]]
        lines += ["", "---", "", "> 验收方会用**同一条复现命令**复跑，只认命令输出，不认描述。"]
        (out_dir / f"{o['id']}.md").write_text("\n".join(lines) + "\n", encoding="utf-8")

    print(f"已渲染：README.md + {len(orders)} 份工单 → orders/{args.project}/")
    print("ORDERS RENDER PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
