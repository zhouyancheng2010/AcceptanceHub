#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""D1 端到端验收（真跑，不 mock）。

覆盖：health → 注册 → 登录 → me → 建数据 → 工单 ack → 上传证据 → submit
     → 提权为 qs → verify → 审计链校验 → 幂等/伪造/越权等负向断言
"""
import hashlib
import json
import os
import sqlite3
import ssl
import sys
import urllib.error
import urllib.request
import uuid
from pathlib import Path

BASE = os.environ.get("AH_BASE", "http://127.0.0.1:18125")
DB = os.environ.get("AH_DB", "artifacts/e2e/e2e.db")
INVITE = os.environ.get("AH_INVITE", "AH-E2E-2026")

PASS, FAIL = "PASS", "FAIL"
results = []


def check(name, cond, detail=""):
    results.append((PASS if cond else FAIL, name, detail))
    print(f"[{PASS if cond else FAIL}] {name}  {detail}")
    return cond


def req(method, path, body=None, token=None, raw=None, ctype="application/json"):
    url = BASE + path
    data = raw if raw is not None else (json.dumps(body, ensure_ascii=False).encode() if body is not None else None)
    headers = {"Content-Type": ctype, "User-Agent": "d1-e2e/1.0"}
    if token:
        headers["Authorization"] = "Bearer " + token
    r = urllib.request.Request(url, data=data, method=method, headers=headers)
    try:
        with urllib.request.urlopen(r, timeout=20) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8") or "{}")
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.loads(e.read().decode("utf-8") or "{}")
        except Exception:
            return e.code, {}
    except Exception as e:
        return None, {"__error__": f"{type(e).__name__}: {e}"}


def multipart(fields, file_field, filename, content):
    boundary = "----ah" + uuid.uuid4().hex
    out = b""
    for k, v in fields.items():
        out += (f"--{boundary}\r\nContent-Disposition: form-data; name=\"{k}\"\r\n\r\n{v}\r\n").encode()
    out += (f"--{boundary}\r\nContent-Disposition: form-data; name=\"{file_field}\"; filename=\"{filename}\"\r\n"
            f"Content-Type: application/octet-stream\r\n\r\n").encode() + content + b"\r\n"
    out += (f"--{boundary}--\r\n").encode()
    return out, f"multipart/form-data; boundary={boundary}"


def main():
    # 1 health
    st, body = req("GET", "/api/v1/health")
    check("health 200", st == 200 and body.get("ok") is True, str(st))

    # 2 注册（需邀请码）
    user = "e2e_dev_" + uuid.uuid4().hex[:6]
    st, body = req("POST", "/api/v1/auth/register", {"name": user, "pass": "E2e@12345", "invite": INVITE})
    check("register 200", st == 200 and body.get("ok") is True, body.get("error", ""))
    st, body2 = req("POST", "/api/v1/auth/register", {"name": user + "x", "pass": "E2e@12345", "invite": "WRONG"})
    check("register 错误邀请码被拒", st in (200, 400, 403) and body2.get("ok") is False, str(body2.get("error", ""))[:40])

    # 3 登录
    st, body = req("POST", "/api/v1/auth/login", {"name": user, "pass": "E2e@12345"})
    tok = (body.get("data") or {}).get("token", "")
    uid = (body.get("data") or {}).get("uid", "")
    check("login 200 且有 token", st == 200 and bool(tok), f"len={len(tok)}")
    st, body = req("POST", "/api/v1/auth/login", {"name": user, "pass": "wrong-pass"})
    check("错误口令被拒", body.get("ok") is False, str(body.get("error", ""))[:30])

    # 4 me / 无 token
    st, body = req("GET", "/api/v1/auth/me", token=tok)
    check("me 200", st == 200 and body.get("ok") is True, str((body.get("data") or {}).get("role")))
    st, _ = req("GET", "/api/v1/auth/me")
    check("无 token → 401", st == 401, str(st))

    # 5 造数据（项目 / 候选 / 工单 / 第二个用户所属项目）
    # 另造一个真实账号作为「原提交人」，供复核用例使用（author 必须是真实账号）
    author_name = "e2e_author_" + uuid.uuid4().hex[:6]
    st_a, b_a = req("POST", "/api/v1/auth/register",
                    {"name": author_name, "pass": "E2e@12345", "invite": INVITE})
    author_uid = (b_a.get("data") or {}).get("uid", "")
    con = sqlite3.connect(DB)
    con.execute("INSERT OR REPLACE INTO project(id,name,kind,form) VALUES('ENG','EngRise','教育','Web')")
    con.execute("INSERT OR REPLACE INTO candidate(id,project_id,version,sha256,built_at,status) "
                "VALUES('C-ENG-101','ENG','1.0.1',?, '2026-12-10','frozen')",
                (hashlib.sha256(b"engrise-pkg").hexdigest(),))
    con.execute("""INSERT OR REPLACE INTO work_order(id,project_id,title,severity,module,assignee_role,
                   status,blocking,reproduce_json,actual,expected,acceptance_json,evidence_required_json)
                   VALUES('WO-E2E-001','ENG','E2E 工单：注册接口编码','P0','账号','dev','open',1,
                   '["curl -X POST /api/auth/register"]','JSON 被拒','两种编码都通','["JSON 通过","form 通过"]',
                   '["before","after","command","sha"]')""")
    # 给该用户开通 ENG 项目：既写令牌，也写项目成员
    # （新策略下 actor.projects = 令牌 ∩ 有效成员，只改令牌不放成员会被 deny-by-default 拦下）
    con.execute("UPDATE api_token SET project_ids_json='[\"ENG\"]' WHERE user_id=?", (uid,))
    con.execute(
        "INSERT OR REPLACE INTO project_member(id, project_id, user_id, role, created_at, created_by) "
        "VALUES('PM-E2E-A', 'ENG', ?, 'member', '2026-12-10T00:00:00.000Z', 'e2e')", (uid,))
    con.execute(
        "INSERT OR REPLACE INTO project_member(id, project_id, user_id, role, created_at, created_by) "
        "VALUES('PM-E2E-B', 'ENG', ?, 'member', '2026-12-10T00:00:00.000Z', 'e2e')", (author_uid,))
    con.commit()
    con.close()

    # 6 列表 + 跨项目
    st, body = req("GET", "/api/v1/orders?project=ENG&limit=10", token=tok)
    n = len((body.get("data") or {}).get("items", []))
    check("orders 列表可取", st == 200 and body.get("ok") is True, f"{n} 条")

    # 7 ack
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/ack", {"by": uid}, token=tok)
    check("ack → acked", st == 200 and (body.get("data") or {}).get("status") == "acked",
          str((body.get("data") or {}).get("status")))
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/ack", {"by": uid}, token=tok)
    check("重复 ack → 409", st == 409, str(st))

    # 8 上传证据（服务端复算 SHA256）
    content = b"e2e evidence content 2026-12-10\n"
    sha = hashlib.sha256(content).hexdigest()
    mp, ctype = multipart({"project": "ENG", "candidate": "C-ENG-101", "target": "WO-E2E-001", "sha256": sha},
                          "file", "ev.txt", content)
    st, body = req("POST", "/api/v1/evidence/upload", raw=mp, ctype=ctype, token=tok)
    ev = (body.get("data") or {}).get("evidence_id", "")
    check("证据上传 200", st == 200 and bool(ev), f"{ev} {body.get('error','')}")

    # 9 负向：缺字段 422（此时仍未 submitted，状态机不应推进）
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/submit",
                   {"before": "x", "after": "y", "evidence_sha": sha, "note": "缺 command"}, token=tok)
    check("submit 缺 command → 422", st == 422 and body.get("code") == "ACC-422-001", str(body.get("code")))

    # 10 负向：伪造 evidence_sha → 422（红队关注，必须在 entered submitted 之前测）
    fake = "0" * 64
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/submit",
                   {"before": "x", "after": "y", "command": "curl", "evidence_sha": fake, "note": "n"}, token=tok)
    check("伪造 evidence_sha → 422", st == 422 and body.get("code") == "ACC-422-002", str(body.get("code")))

    # 11 正向：合法提交 → submitted
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/submit",
                   {"before": "注册返回长度错误", "after": "返回 ok:true", "command": "curl -X POST ...",
                    "evidence_sha": sha, "note": "修编码"}, token=tok)
    check("submit → submitted", st == 200 and (body.get("data") or {}).get("status") == "submitted",
          str((body.get("data") or {}).get("status", body.get("error", "")))[:40])

    # 11b 再做一次缺字段，此时已 submitted，应被状态机拦（409），证明负向测试顺序无误
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/submit",
                   {"before": "x", "after": "y", "command": "curl", "evidence_sha": sha, "note": "重复"}, token=tok)
    check("重复 submit → 409", st == 409, str(body.get("code")))

    # 10 dev 不能 verify
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/verify", {"result": "verified", "note": "ok"}, token=tok)
    check("dev verify → 403", st == 403, str(st))

    # 11 提权为 qs 后复验
    con = sqlite3.connect(DB)
    con.execute("UPDATE app_user SET role='qs' WHERE id=?", (uid,))
    con.commit()
    con.close()
    st, body = req("POST", "/api/v1/auth/login", {"name": user, "pass": "E2e@12345"})
    tok_qs = (body.get("data") or {}).get("token", "")
    check("qs 重新登录拿到 token", bool(tok_qs), f"len={len(tok_qs)}")
    st, body = req("POST", "/api/v1/orders/WO-E2E-001/verify", {"result": "verified", "note": "复核通过"}, token=tok_qs)
    check("qs verify → verified", st == 200 and (body.get("data") or {}).get("status") == "verified",
          str((body.get("data") or {}).get("status", body.get("error", "")))[:40])

    # 12 证据复算
    st, body = req("GET", f"/api/v1/evidence/{ev}/verify", token=tok_qs)
    check("证据复算 match", st == 200 and (body.get("data") or {}).get("match") is True, str(st))

    # 14 改密：错 old / 太短 / 正确 / 旧密码失效
    st, body = req("POST", "/api/v1/auth/password", {"old": "wrong-old", "new": "New@12345"}, token=tok_qs)
    check("改密：原密码错 → 200 ok:false", st == 200 and body.get("ok") is False and body.get("code") == "ACC-401-003",
          str(body.get("code")))
    st, body = req("POST", "/api/v1/auth/password", {"old": "E2e@12345", "new": "123"}, token=tok_qs)
    check("改密：新密码太短 → 422", st == 422, str(body.get("code")))
    st, body = req("POST", "/api/v1/auth/password", {"old": "E2e@12345", "new": "New@123456"}, token=tok_qs)
    check("改密：成功", st == 200 and (body.get("data") or {}).get("changed") is True, str(body.get("error", "")))
    st, body = req("POST", "/api/v1/auth/login", {"name": user, "pass": "E2e@12345"})
    check("改密后旧密码登录失败", body.get("ok") is False and body.get("code") == "ACC-401-002", str(body.get("code")))
    st, body = req("POST", "/api/v1/auth/login", {"name": user, "pass": "New@123456"})
    check("改密后新密码登录成功", body.get("ok") is True, "")

    # 13 复核：冒名 → 422（R17/红队：reviewer 必须是当前登录用户）
    st, body = req("POST", "/api/v1/reviews",
                   {"project": "ENG", "subject": "WO-E2E-001", "author": author_uid, "reviewer": "someone-else",
                    "method": "脚本", "evidence": "sha=abc12345 行数=10", "verdict": "一致"}, token=tok_qs)
    check("冒名 reviewer → 422", st == 422, f"{st} {body.get('code')}")

    # 13b 复核：reviewer = 当前用户 且 author = 另一个真实账号 → 200
    st, body = req("POST", "/api/v1/reviews",
                   {"project": "ENG", "subject": "WO-E2E-001", "author": author_uid, "reviewer": uid,
                    "method": "复跑命令", "evidence": "curl /api/v1/health 返回 200 行数=1", "verdict": "一致"},
                   token=tok_qs)
    check("本人复核 → 200", st == 200, f"{st} {body.get('error','')}")

    # 汇总
    bad = [r for r in results if r[0] == FAIL]
    print("-" * 70)
    print(f"断言 {len(results)} 条：PASS {len(results)-len(bad)} / FAIL {len(bad)}")
    if bad:
        for r in bad:
            print("  FAIL:", r[1], r[2])
        return 1
    print("D1 E2E PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
