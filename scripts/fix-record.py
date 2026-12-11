#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""修复单：**证据先行**的强制载体（标准 §15）。

规则：任何代码修改必须挂在一条修复单下，修复单必须包含
  1 证据（复现时抓到的原始记录：探针 JSONL / 抓包 / 日志，含哈希与时间）
  2 观察（实际看到什么，引用证据里的字段，不许写"可能/看起来"）
  3 根因（指向代码位置或配置项）
  4 改动（改了哪些文件、为什么这样改）
  5 复验（改完后同一探针的对照记录：改前 vs 改后）

用法：
  # 生成模板（会打印到 stdout，重定向成文件再填）
  python scripts/fix-record.py --template chmod > artifacts/fixes/FIX-001.json

  # 校验（必须先有证据，否则直接失败）
  python scripts/fix-record.py --check artifacts/fixes/FIX-001.json
  python scripts/fix-record.py --check artifacts/fixes/*.json --json

退出码：0 = 全部合规；1 = 有缺项（阻断提交/交付）
"""
import argparse
import json
import sys
from pathlib import Path

TEMPLATE = {
    "id": "FIX-000",
    "title": "一句话说明修的是什么",
    "severity": "P1",
    "standard_clause": "§15.2 证据先行",
    "evidence": {
        "collected_at": "YYYY-MM-DDTHH:MM:SS+08:00",
        "method": "python scripts/probe.py GET http://127.0.0.1:18124/api/v1/xxx",
        "file": "artifacts/evidence/probe-YYYYMMDD.jsonl",
        "record_index": 1,
        "response_status": 500,
        "response_sha256": "<64 hex>",
        "note_observed": "实际看到的（引用响应字段，不写推测）"
    },
    "root_cause": {
        "where": "server/xxx.cpp:123",
        "why": "为什么会发生（机制层面）"
    },
    "change": {
        "files": ["server/xxx.cpp"],
        "summary": "怎么改的",
        "risk": "这次改动可能影响什么"
    },
    "verify": {
        "collected_at": "YYYY-MM-DDTHH:MM:SS+08:00",
        "method": "同一条探针命令",
        "file": "artifacts/evidence/probe-YYYYMMDD.jsonl",
        "record_index": 2,
        "response_status": 200,
        "response_sha256": "<64 hex>",
        "result": "改后应变成什么"
    }
}

REQ_EV = ["collected_at", "method", "file", "response_status"]
REQ_CAUSE = ["where", "why"]
REQ_CHANGE = ["files", "summary"]
REQ_VERIFY = ["collected_at", "method", "file", "response_status", "result"]
BANNED_WORDS = ["可能", "大概", "应该", "看起来", "估计", "猜测", "似乎"]


def check_one(path: Path):
    problems = []
    try:
        d = json.loads(path.read_text(encoding="utf-8-sig"))
    except Exception as e:
        return [f"JSON 解析失败：{e}"]

    fid = d.get("id") or path.name

    ev = d.get("evidence") or {}
    for k in REQ_EV:
        if not str(ev.get(k, "")).strip():
            problems.append(f"{fid}: evidence 缺 {k}")
    if ev.get("response_sha256") and len(str(ev["response_sha256"])) not in (32, 64):
        problems.append(f"{fid}: evidence.response_sha256 不是 32/64 位哈希")
    if ev.get("file") and not Path(str(ev["file"])).exists():
        problems.append(f"{fid}: 证据文件不存在：{ev['file']}")

    cause = d.get("root_cause") or {}
    for k in REQ_CAUSE:
        if not str(cause.get(k, "")).strip():
            problems.append(f"{fid}: root_cause 缺 {k}")

    ch = d.get("change") or {}
    for k in REQ_CHANGE:
        if not ch.get(k):
            problems.append(f"{fid}: change 缺 {k}")

    ver = d.get("verify") or {}
    for k in REQ_VERIFY:
        if not str(ver.get(k, "")).strip():
            problems.append(f"{fid}: verify 缺 {k}（没有复验对照就不算修好）")
    if ver.get("file") and not Path(str(ver["file"])).exists():
        problems.append(f"{fid}: 复验证据文件不存在：{ver['file']}")

    # 禁止臆测用词（检查 evidence.note_observed / root_cause.why / change.summary）
    for field, text in (
        ("evidence.note_observed", ev.get("note_observed", "")),
        ("root_cause.why", cause.get("why", "")),
        ("change.summary", ch.get("summary", "")),
    ):
        for w in BANNED_WORDS:
            if w in str(text):
                problems.append(f"{fid}: {field} 出现臆测用词「{w}」——请改成证据里的实际字段")

    return problems


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--template", nargs="?", const="FIX-000", help="打印模板")
    ap.add_argument("--write", default="", help="配合 --template：直接把模板写到该路径（UTF-8 无 BOM）")
    ap.add_argument("--check", nargs="*", default=[])
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    if args.template is not None:
        t = dict(TEMPLATE)
        t["id"] = args.template
        text = json.dumps(t, ensure_ascii=False, indent=2) + "\n"
        if args.write:
            out = Path(args.write)
            out.parent.mkdir(parents=True, exist_ok=True)
            # 显式写 UTF-8 无 BOM：PowerShell 的 `>` 会写成 UTF-16，导致后续 JSON 解析失败
            out.write_text(text, encoding="utf-8")
            print(f"已写入模板：{out}（UTF-8 无 BOM）")
        else:
            print(text, end="")
        return 0

    if not args.check:
        print("用法：--template [id] | --check <文件...>")
        return 2

    all_problems = []
    files = []
    for pat in args.check:
        hits = sorted(Path().glob(pat)) if any(c in pat for c in "*?[") else [Path(pat)]
        for h in hits:
            if not h.exists():
                all_problems.append(f"{h}: 文件不存在")
                continue
            files.append(h)
            all_problems.extend(check_one(h))

    ok = not all_problems
    if args.json:
        print(json.dumps({"ok": ok, "files": [str(f) for f in files], "problems": all_problems},
                         ensure_ascii=False, indent=1))
    else:
        print(f"修复单校验（标准 §15 证据先行）· {len(files)} 份")
        if all_problems:
            print(f"\nFIX RECORD FAILED: {len(all_problems)} 处不合格")
            for p in all_problems:
                print("  -", p)
            print("\n要求：先跑探针拿到证据（scripts/probe.py），再写修复单，再改代码，最后用同一探针复验。")
        else:
            print("FIX RECORD PASSED（证据/根因/改动/复验 齐全，且无臆测用词）")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
