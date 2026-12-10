#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""WB-01 / WB-02 / WB-04 修复验证（白盒报告里的三条 P0/P1）。

验证点：
  1 空 project_ids 的令牌不再能访问未加入的项目（原 P0 越权）
  2 登录时令牌写入"当前有效成员项目"
  3 成员被移除后，旧令牌立即失效（401）
  4 直接 SQL 改 work_order.status 到非法值 → 被触发器拒绝
  5 非法状态转移 submitted→verified（跳过业务接口）→ 被拒绝
  6 审计表 UPDATE/DELETE → 被拒绝

用法：python scripts/verify-wb-fixes.py
"""
import json
import sqlite3
import sys
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:18124"
DB = "artifacts/dev/accepthub.db"
ADMIN = ("admin", "293930")
results = []


def check(name, cond, detail=""):
    results.append((bool(cond), name, detail))
    print(f"[{'PASS' if cond else 'FAIL'}] {name}  {detail}")


def req(method, path, body=None, token=None, timeout=15):
    url = BASE + path
    data = json.dumps(body, ensure_ascii=False).encode() if body is not None else None
    h = {"User-Agent": "verify-wb/1.0"}
    if data:
        h["Content-Type"] = "application/json"
    if token:
        h["Authorization"] = "Bearer " + token
    r = urllib.request.Request(url, data=data, method=method, headers=h)
    try:
        with urllib.request.urlopen(r, timeout=timeout) as resp:
            return resp.status, json.loads(resp.read().decode() or "{}")
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.loads(e.read().decode() or "{}")
        except Exception:
            return e.code, {}
    except Exception as e:
        return None, {"__error__": str(e)}


def login(name, pwd):
    st, b = req("POST", "/api/v1/auth/login", {"name": name, "pass": pwd})
    return (b.get("data") or {}).get("token", ""), (b.get("data") or {}).get("projects", [])


def main() -> int:
    st, b = req("GET", "/api/v1/health")
    if st != 200:
        print("后端不可用")
        return 1
    print("health:", b.get("data"))

    admin_tok, _ = login(*ADMIN)
    check("admin 登录", bool(admin_tok), f"len={len(admin_tok)}")

    # 造第二个项目 AC（admin 有权建）
    st, b = req("POST", "/api/v1/projects", {"id": "AC", "name": "越权测试项目", "kind": "", "form": ""}, admin_tok)
    check("建第二个项目 AC", st in (200, 409), f"{st}")

    # --- 1/2 空 project_ids 不再放行 ---
    con = sqlite3.connect(DB)
    con.row_factory = sqlite3.Row
    row = con.execute("SELECT id, username FROM app_user WHERE username='bb_ai'").fetchone()
    uid = row["id"] if row else ""
    # 确保 bb_ai 只属于 ENG，不属于 AC
    con.execute("DELETE FROM project_member WHERE user_id=? AND project_id='AC'", (uid,))
    con.commit()
    con.close()

    bb_tok, bb_projects = login("bb_ai", "Bb@123456")
    check("bb_ai 登录", bool(bb_tok), f"projects={bb_projects}")

    st, b = req("GET", "/api/v1/orders?project=AC", token=bb_tok)
    check("WB-01 已修：非成员访问 AC 工单 → 404", st == 404, f"{st}")

    st, b = req("GET", "/api/v1/projects/AC", token=bb_tok)
    check("WB-01 已修：非成员读项目 AC → 404", st == 404, f"{st}")

    # 手工造一个"空 projects"的令牌（模拟旧登录行为），验证仍被拒
    con = sqlite3.connect(DB)
    tok = "manual-empty-" + str(abs(hash(uid)) % 10**8)
    import hashlib
    con.execute("INSERT OR REPLACE INTO api_token(id,user_id,project_ids_json,role,token_hash,expires_at,revoked_at) "
                "VALUES(?,?,'[]','bb',?, '', '')",
                ("TK-EMPTY", uid, hashlib.sha256(tok.encode()).hexdigest()))
    con.commit()
    con.close()
    st, b = req("GET", "/api/v1/orders?project=AC", token=tok)
    check("WB-01 已修：空 project_ids 令牌访问 AC → 404", st == 404, f"{st}")

    # --- 3 移除成员后旧令牌失效 ---
    st, b = req("GET", "/api/v1/orders?project=ENG", token=bb_tok)
    check("bb_ai 可访问 ENG（移除前）", st == 200, f"{st}")
    st, b = req("DELETE", f"/api/v1/projects/ENG/members/{uid}", token=admin_tok)
    check("移除 bb_ai 出 ENG", st == 200, f"{st}")
    st, b = req("GET", "/api/v1/orders?project=ENG", token=bb_tok)
    check("WB-02 已修：移除后旧令牌 → 401（令牌被撤销）", st == 401, f"{st}")
    # 复位：把 bb_ai 加回 ENG
    st, b = req("POST", "/api/v1/projects/ENG/members", {"user_id": uid, "role": "member"}, admin_tok)
    check("复位：bb_ai 重新加入 ENG", st == 200, f"{st}")

    # --- 4/5/6 数据层护栏 ---
    con = sqlite3.connect(DB)
    guard = {}
    try:
        con.execute("UPDATE work_order SET status='flying' WHERE id LIKE 'WO-ENG-%'")
        guard["flying"] = "允许（不应发生）"
    except sqlite3.IntegrityError as e:
        guard["flying"] = f"拒绝：{e}"
    try:
        con.execute("UPDATE work_order SET status='verified' WHERE id IN "
                    "(SELECT id FROM work_order WHERE project_id='ENG' AND status='open' LIMIT 1)")
        guard["open→verified"] = "允许（不应发生）"
    except sqlite3.IntegrityError as e:
        guard["open→verified"] = f"拒绝：{e}"
    try:
        con.execute("UPDATE audit_event SET action='hacked' WHERE seq=1")
        guard["audit update"] = "允许（不应发生）"
    except sqlite3.IntegrityError as e:
        guard["audit update"] = f"拒绝：{e}"
    try:
        con.execute("DELETE FROM audit_event WHERE seq=1")
        guard["audit delete"] = "允许（不应发生）"
    except sqlite3.IntegrityError as e:
        guard["audit delete"] = f"拒绝：{e}"
    con.rollback()
    con.close()

    check("WB-04 已修：非法状态值被拒", guard["flying"].startswith("拒绝"), guard["flying"])
    check("WB-04 已修：跳过接口的状态转移被拒", guard["open→verified"].startswith("拒绝"), guard["open→verified"])
    check("审计 UPDATE 被拒", guard["audit update"].startswith("拒绝"), guard["audit update"])
    check("审计 DELETE 被拒", guard["audit delete"].startswith("拒绝"), guard["audit delete"])

    bad = [r for r in results if not r[0]]
    print("-" * 66)
    print(f"断言 {len(results)} 条：PASS {len(results)-len(bad)} / FAIL {len(bad)}")
    if bad:
        for _, n, d in bad:
            print("  FAIL:", n, d)
        return 1
    print("WB FIXES VERIFIED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
