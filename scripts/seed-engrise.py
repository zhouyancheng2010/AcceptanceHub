#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 EngRise 工单灌入 AcceptanceHub（真实项目第一次跑通全流程）。

做四件事：
  1 登录管理员
  2 建项目 ENG（已存在则跳过）
  3 逐条创建 6 条工单（按 orders/engrise/orders.json）
  4 复核：列表计数 + 每条状态

用法：
  python scripts/seed-engrise.py --db artifacts/dev/accepthub.db --pass 293930
"""
import argparse
import json
import sqlite3
import sys
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "orders" / "engrise" / "orders.json"
PROJECT = "ENG"


def api(base, method, path, body=None, token=None, timeout=20):
    url = base + path
    data = json.dumps(body, ensure_ascii=False).encode() if body is not None else None
    h = {"User-Agent": "seed-engrise/1.0"}
    if data:
        h["Content-Type"] = "application/json"
    if token:
        h["Authorization"] = "Bearer " + token
    req = urllib.request.Request(url, data=data, method=method, headers=h)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read().decode() or "{}")
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.loads(e.read().decode() or "{}")
        except Exception:
            return e.code, {}
    except Exception as e:
        return None, {"__error__": f"{type(e).__name__}: {e}"}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default="http://127.0.0.1:18124")
    ap.add_argument("--db", default="artifacts/dev/accepthub.db")
    ap.add_argument("--user", default="admin")
    ap.add_argument("--pass", dest="pwd", default="293930")
    args = ap.parse_args()

    if not SRC.exists():
        print(f"FAILED: 找不到 {SRC}")
        return 1
    data = json.loads(SRC.read_text(encoding="utf-8"))
    orders = data["orders"]

    st, b = api(args.base, "GET", "/api/v1/health")
    if st != 200:
        print("FAILED: 后端不可用")
        return 1

    st, b = api(args.base, "POST", "/api/v1/auth/login", {"name": args.user, "pass": args.pwd})
    tok = (b.get("data") or {}).get("token", "")
    if not tok:
        print("FAILED: 登录失败", b.get("error"))
        return 1
    print(f"登录成功：{args.user}")

    # 建项目
    st, b = api(args.base, "POST", "/api/v1/projects",
                {"id": PROJECT, "name": "EngRise 英语备考系统", "kind": "教育", "form": "Web后台"}, tok)
    if st == 200:
        print(f"项目 {PROJECT} 已创建")
    elif st == 409:
        print(f"项目 {PROJECT} 已存在，跳过")
    else:
        print(f"FAILED: 建项目 {st} {b.get('error')}")
        return 1

    # 管理员绑定项目（admin 天然全项目，但显式加成员便于审计可见）
    con = sqlite3.connect(args.db)
    uid = con.execute("SELECT id FROM app_user WHERE username=?", (args.user,)).fetchone()
    if uid:
        con.execute("INSERT OR IGNORE INTO project_member(id, project_id, user_id, role) "
                    "VALUES(?,?,?,'owner')", ("PM-" + uid[0], PROJECT, uid[0]))
        con.commit()
    con.close()

    created = skipped = failed = 0
    for o in orders:
        payload = {
            "project": PROJECT,
            "title": o["title"],
            "severity": o["severity"],
            "module": o.get("module", ""),
            "assignee_role": o.get("assignee_role", "dev"),
            "blocking": 1 if o.get("blocking") else 0,
            "reproduce": o.get("reproduce", []),
            "actual": o.get("actual", ""),
            "expected": o.get("expected", ""),
            "acceptance": o.get("acceptance", []),
            "evidence_required": o.get("evidence_required", []),
        }
        st, b = api(args.base, "POST", "/api/v1/orders", payload, tok)
        if st == 200:
            created += 1
            oid = (b.get("data") or {}).get("id", "")
            print(f"  + {o['id']} → {oid}  [{o['severity']}] {o['title'][:34]}")
        elif st == 409:
            skipped += 1
            print(f"  = {o['id']} 已存在，跳过")
        else:
            failed += 1
            print(f"  ! {o['id']} 失败 {st} {b.get('error')}")

    # 复核
    st, b = api(args.base, "GET", f"/api/v1/orders?project={PROJECT}&limit=50", token=tok)
    items = (b.get("data") or {}).get("items") or []
    print("-" * 66)
    print(f"创建 {created} / 跳过 {skipped} / 失败 {failed}")
    print(f"列表复核：{len(items)} 条")
    for it in items:
        print(f"  {it['id']:<14} {it['severity']:<3} {it['status']:<10} {it['title'][:40]}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
