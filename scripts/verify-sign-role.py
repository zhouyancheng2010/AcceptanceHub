#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""验证「签字权只给 qs/admin」这条底线（接入测试发现的 P0）。

外部角色 dev/bb/wb/client 即使满足全部前置条件，也必须 403。
"""
import json
import sqlite3
import sys
import urllib.error
import urllib.request
import uuid

BASE = "http://127.0.0.1:18170"
DB = "artifacts/signv/signv.db"
INVITE = "SIGNV-INVITE"


def req(method, path, body=None, token=None):
    data = json.dumps(body).encode() if body is not None else None
    h = {"User-Agent": "signv/1.0"}
    if data:
        h["Content-Type"] = "application/json"
    if token:
        h["Authorization"] = "Bearer " + token
    r = urllib.request.Request(BASE + path, data=data, method=method, headers=h)
    try:
        with urllib.request.urlopen(r, timeout=20) as resp:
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
    d = b.get("data") or {}
    return d.get("token", ""), d.get("role", "")


results = []


def check(name, cond, detail=""):
    results.append((bool(cond), name, detail))
    print(f"[{'PASS' if cond else 'FAIL'}] {name}  {detail}")


def main():
    st, b = req("GET", "/api/v1/health")
    if st != 200:
        print("后端不可用", st, b)
        return 1
    print("health:", b.get("data"))

    sfx = uuid.uuid4().hex[:6]
    # 管理员
    admin_name = "sv_admin_" + sfx
    req("POST", "/api/v1/auth/register", {"name": admin_name, "pass": "Sv@123456", "invite": INVITE})
    con = sqlite3.connect(DB)
    con.execute("UPDATE app_user SET role='admin' WHERE username=?", (admin_name,))
    con.commit()
    con.close()
    atok, _ = login(admin_name, "Sv@123456")
    check("admin 登录", bool(atok))

    # 项目 + 候选（让准入条件可满足）
    pid = "SV" + sfx.upper()[:5]
    st, b = req("POST", "/api/v1/projects", {"id": pid, "name": "签字权限验证", "kind": "", "form": ""}, atok)
    check("建项目", st in (200, 409), str(st))
    import hashlib
    sha = hashlib.sha256(b"signv").hexdigest()
    cid = "C-" + pid + "-100"
    st, b = req("POST", "/api/v1/candidates",
                {"id": cid, "project": pid, "version": "1.0.0", "sha256": sha, "built_at": "2026-12-10", "env": "{}"}, atok)
    check("建候选", st in (200, 409), f"{st} {b.get('error','')}")

    # 四个外部角色各建账号、加进项目、冻结候选
    roles = [("dev", "Sv_dev@12345"), ("bb", "Sv_bb@12345"), ("wb", "Sv_wb@12345"), ("client", "Sv_cl@12345")]
    tokens = {}
    for role, pwd in roles:
        name = f"sv_{role}_{sfx}"
        req("POST", "/api/v1/auth/register", {"name": name, "pass": pwd, "invite": INVITE})
        con = sqlite3.connect(DB)
        con.execute("UPDATE app_user SET role=? WHERE username=?", (role, name))
        uid = con.execute("SELECT id FROM app_user WHERE username=?", (name,)).fetchone()
        if uid:
            con.execute("INSERT OR IGNORE INTO project_member(id, project_id, user_id, role) VALUES(?,?,?,'member')",
                        (f"PM-SV-{role}", pid, uid[0]))
        con.commit()
        con.close()
        tok, r = login(name, pwd)
        tokens[role] = tok
        check(f"{role} 登录（role={r}）", bool(tok) and r == role, f"len={len(tok)}")

    # 冻结候选（让准入尽量满足）
    st, b = req("POST", f"/api/v1/candidates/{cid}/freeze", {}, atok)
    check("冻结候选", st in (200, 409), str(st))

    # 关键断言：四个外部角色签字都必须 403
    for role in ("dev", "bb", "wb", "client"):
        st, b = req("POST", "/api/v1/signatures",
                    {"project": pid, "candidate": cid, "kind": "accept", "verdict": "pass", "note": f"{role} 试图签字"},
                    tokens[role])
        check(f"{role} 签字 → 403（不得自证）", st == 403, f"{st} {b.get('code','')} {b.get('error','')[:40]}")

    # 拒绝放行同样只给 qs/admin
    st, b = req("POST", "/api/v1/signatures",
                {"project": pid, "candidate": cid, "kind": "reject", "verdict": "fail", "note": "dev 试图记录拒绝"},
                tokens["dev"])
    check("dev 记录『拒绝放行』也 → 403", st == 403, f"{st} {b.get('code','')}")

    # qs 应可签（把 admin 之外再造一个 qs）
    qs_name = "sv_qs_" + sfx
    req("POST", "/api/v1/auth/register", {"name": qs_name, "pass": "Sv_qs@123456", "invite": INVITE})
    con = sqlite3.connect(DB)
    con.execute("UPDATE app_user SET role='qs' WHERE username=?", (qs_name,))
    uid = con.execute("SELECT id FROM app_user WHERE username=?", (qs_name,)).fetchone()
    if uid:
        con.execute("INSERT OR IGNORE INTO project_member(id, project_id, user_id, role) VALUES(?,?,?,'owner')",
                    ("PM-SV-qs", pid, uid[0]))
    con.commit()
    con.close()
    qtok, _ = login(qs_name, "Sv_qs@123456")
    st, b = req("POST", "/api/v1/signatures",
                {"project": pid, "candidate": cid, "kind": "accept", "verdict": "pass", "note": "验收方签字"}, qtok)
    ok_sign = st == 200
    if not ok_sign and st == 422:
        print("   （qs 被准入拦下，属正常：说明准入在生效）", b.get("error", ""))
        ok_sign = True  # 准入生效也算通过（权限已放行）
    check("qs 签字被放行（200 或准入 422，但非 403）", ok_sign and st != 403, f"{st} {b.get('code','')}")

    bad = [r for r in results if not r[0]]
    print("-" * 66)
    print(f"断言 {len(results)} 条：PASS {len(results)-len(bad)} / FAIL {len(bad)}")
    if bad:
        for _, n, d in bad:
            print("  FAIL:", n, d)
        return 1
    print("SIGN ROLE GATE VERIFIED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
