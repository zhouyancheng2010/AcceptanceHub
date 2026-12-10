#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""审计链校验（防篡改）。

用法：
  python scripts/verify-audit.py --db data/accepthub.db
  python scripts/verify-audit.py --jsonl artifacts/audit.jsonl
  python scripts/verify-audit.py --db data/accepthub.db --json     # 机器可读输出

判定：
  逐条重算 hash = sha256(canonical(seq, prev_hash, at, actor, role, action, target, detail, server_at))
  任一条不匹配、或 prev_hash 断开 → 退出码 1，并指出第一处断裂的 seq
只依赖标准库。
"""
import argparse
import hashlib
import json
import sqlite3
import sys

ZERO = "0" * 64
FIELDS = ["seq", "prev_hash", "at", "actor", "role", "action", "target", "detail", "server_at"]


def canonical(obj: dict) -> bytes:
    """稳定的规范序列化：键排序、无多余空白、UTF-8 原样（不转义中文）。"""
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")


def chain_hash(rec: dict) -> str:
    return hashlib.sha256(canonical({k: rec[k] for k in FIELDS if k != "hash"})).hexdigest()


def load_db(path: str):
    con = sqlite3.connect(path)
    con.row_factory = sqlite3.Row
    rows = con.execute(
        "SELECT seq, prev_hash, hash, at, actor, role, action, target, detail, server_at "
        "FROM audit_event ORDER BY seq ASC"
    ).fetchall()
    con.close()
    return [dict(r) for r in rows]


def load_jsonl(path: str):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                out.append(json.loads(line))
    return sorted(out, key=lambda r: r["seq"])


def verify(events):
    """返回 (ok, 问题列表)。"""
    problems = []
    prev = ZERO
    expected_seq = None
    for i, ev in enumerate(events, 1):
        if expected_seq is None:
            expected_seq = ev["seq"]
        if ev["seq"] != expected_seq:
            problems.append(f"seq 不连续：期望 {expected_seq}，实际 {ev['seq']}")
        if ev["prev_hash"] != prev:
            problems.append(f"seq={ev['seq']} prev_hash 断裂")
        calc = chain_hash(ev)
        if calc != ev["hash"]:
            problems.append(f"seq={ev['seq']} 哈希不匹配（记录被修改？）")
        prev = ev["hash"]
        expected_seq = ev["seq"] + 1
    return (len(problems) == 0), problems


def main():
    ap = argparse.ArgumentParser()
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--db", help="SQLite 数据库路径")
    src.add_argument("--jsonl", help="审计事件 JSONL 导出")
    ap.add_argument("--json", action="store_true", help="输出机器可读结果")
    args = ap.parse_args()

    events = load_db(args.db) if args.db else load_jsonl(args.jsonl)
    if not events:
        print("VERIFY FAILED: 没有任何审计事件")
        return 1

    ok, problems = verify(events)
    result = {
        "events": len(events),
        "tail_hash": events[-1]["hash"],
        "ok": ok,
        "problems": problems[:20],
    }
    if args.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        print(f"审计事件 {len(events)} 条 · 尾哈希 {events[-1]['hash'][:16]}…")
        if ok:
            print("AUDIT CHAIN OK")
        else:
            print("AUDIT CHAIN BROKEN")
            for p in problems[:20]:
                print(" -", p)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
