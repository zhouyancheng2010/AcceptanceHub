#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""D2 端到端验收：项目 / 候选 / 成员授权。

覆盖：
  1 管理员建项目（合法/非法 ID/重复）
  2 非成员看不到项目（404 而非 403）
  3 加成员后可见
  4 候选：合法 / sha 非 64hex / 同版本重复
  5 冻结：首次成功、再次 409
  6 移除成员（软删除）后不可见
  7 跨项目边界
  8 审计链校验

用法：
  python scripts/e2e-d2.py --base http://127.0.0.1:18140 --db artifacts/d2/d2.db
"""
import argparse
import hashlib
import json
import os
import sqlite3
import sys
import urllib.error
import urllib.request
import uuid

PASS, FAIL = "PASS", "FAIL"
results = []


def check(name, cond, detail=""):
    results.append((PASS if cond else FAIL, name, detail))
    print(f"[{PASS if cond else FAIL}] {name}  {detail}")
    return cond


class Api:
    def __init__(self, base):
        self.base = base.rstrip("/")

    def req(self, method, path, body=None, token=None, timeout=20):
        url = self.base + path
        data = json.dumps(body, ensure_ascii=False).encode() if body is not None else None
        headers = {"User-Agent": "d2-e2e/1.0"}
        if data:
            headers["Content-Type"] = "application/json"
        if token:
            headers["Authorization"] = "Bearer " + token
        r = urllib.request.Request(url, data=data, method=method, headers=headers)
        try:
            with urllib.request.urlopen(r, timeout=timeout) as resp:
                return resp.status, json.loads(resp.read().decode("utf-8") or "{}")
        except urllib.error.HTTPError as e:
            try:
                return e.code, json.loads(e.read().decode("utf-8") or "{}")
            except Exception:
                return e.code, {}
        except Exception as e:
            return None, {"__error__": f"{type(e).__name__}: {e}"}

    def get(self, p, token=None):
        return self.req("GET", p, None, token)

    def post(self, p, b, token=None):
        return self.req("POST", p, b, token)

    def delete(self, p, token=None):
        return self.req("DELETE", p, None, token)


def items_of(body):
    d = body.get("data") or {}
    if isinstance(d, list):
        return d
    return d.get("items") or []


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default=os.environ.get("AH_BASE", "http://127.0.0.1:18140"))
    ap.add_argument("--db", default=os.environ.get("AH_DB", "artifacts/d2/d2.db"))
    ap.add_argument("--invite", default=os.environ.get("AH_INVITE", "AH-D2-2026"))
    args = ap.parse_args()

    api = Api(args.base)
    suffix = uuid.uuid4().hex[:6]
    admin_name = "d2_admin_" + suffix
    dev_name = "d2_dev_" + suffix

    # 0 健康
    st, body = api.get("/api/v1/health")
    if not check("health 200", st == 200 and body.get("ok") is True, str(st)):
        print("后端不可用，终止")
        return 1

    # 1 注册两个用户，并把其中一个提为 admin
    st, b1 = api.post("/api/v1/auth/register", {"name": admin_name, "pass": "D2@12345", "invite": args.invite})
    st, b2 = api.post("/api/v1/auth/register", {"name": dev_name, "pass": "D2@12345", "invite": args.invite})
    check("注册两个用户", b1.get("ok") is True and b2.get("ok") is True,
          f"{b1.get('error','')} {b2.get('error','')}")
    admin_uid = (b1.get("data") or {}).get("uid", "")
    dev_uid = (b2.get("data") or {}).get("uid", "")

    # 直接改库提权（admin 只能用 SQL 造，因为没有"成为管理员"的接口）
    con = sqlite3.connect(args.db)
    con.execute("UPDATE app_user SET role='admin' WHERE id=?", (admin_uid,))
    con.commit()
    con.close()

    st, b = api.post("/api/v1/auth/login", {"name": admin_name, "pass": "D2@12345"})
    admin_tok = (b.get("data") or {}).get("token", "")
    st, b = api.post("/api/v1/auth/login", {"name": dev_name, "pass": "D2@12345"})
    dev_tok = (b.get("data") or {}).get("token", "")
    check("两个 token", bool(admin_tok) and bool(dev_tok), f"admin={len(admin_tok)} dev={len(dev_tok)}")

    # 2 建项目
    pid = "D2" + suffix.upper()[:6]
    st, b = api.post("/api/v1/projects", {"id": pid, "name": "D2 测试项目", "kind": "内部工具", "form": "Web后台"}, admin_tok)
    check("admin 建项目 → 200", st == 200 and b.get("ok") is True, f"{st} {b.get('error','')}")

    st, b = api.post("/api/v1/projects", {"id": pid, "name": "重复", "kind": "", "form": ""}, admin_tok)
    check("重复建项目 → 409", st == 409, str(st))

    st, b = api.post("/api/v1/projects", {"id": "bad id", "name": "非法", "kind": "", "form": ""}, admin_tok)
    check("非法项目 ID → 422", st == 422, str(st))

    # 3 非成员不可见（deny-by-default）
    st, b = api.get("/api/v1/projects", dev_tok)
    ids = [p.get("id") for p in items_of(b)]
    check("非成员列表为空", st == 200 and pid not in ids, f"{len(ids)} 个")

    st, b = api.get(f"/api/v1/projects/{pid}", dev_tok)
    check("非成员访问项目 → 404（不是 403）", st == 404, str(st))

    # 4 加成员
    st, b = api.post(f"/api/v1/projects/{pid}/members", {"user_id": dev_uid, "role": "member"}, admin_tok)
    check("加入成员 → 200", st == 200 and b.get("ok") is True, f"{st} {b.get('error','')}")

    st, b = api.post(f"/api/v1/projects/{pid}/members", {"user_id": dev_uid, "role": "member"}, admin_tok)
    check("重复加成员 → 409", st == 409, str(st))

    st, b = api.get("/api/v1/projects", dev_tok)
    ids = [p.get("id") for p in items_of(b)]
    check("加入后能看到项目", pid in ids, f"{ids}")

    st, b = api.get(f"/api/v1/projects/{pid}/members", dev_tok)
    check("成员可查成员列表", st == 200 and b.get("ok") is True, str(st))

    # 5 候选
    sha_ok = hashlib.sha256(f"d2-{suffix}".encode()).hexdigest()
    cid = "C-" + pid + "-100"
    st, b = api.post("/api/v1/candidates",
                     {"id": cid, "project": pid, "version": "1.0.0", "sha256": sha_ok, "built_at": "2026-12-10", "env": "{}"},
                     dev_tok)
    check("建候选 → 200", st == 200 and b.get("ok") is True, f"{st} {b.get('error','')}")

    st, b = api.post("/api/v1/candidates",
                     {"id": cid + "x", "project": pid, "version": "1.0.0", "sha256": sha_ok, "built_at": "", "env": "{}"},
                     dev_tok)
    check("同项目同版本重复 → 409", st == 409, str(st))

    st, b = api.post("/api/v1/candidates",
                     {"id": cid + "y", "project": pid, "version": "1.0.1", "sha256": "abc", "built_at": "", "env": "{}"},
                     dev_tok)
    check("sha 非 64hex → 422", st == 422, str(st))

    st, b = api.get(f"/api/v1/candidates?project={pid}", dev_tok)
    check("候选列表可取", st == 200 and any(c.get("id") == cid for c in items_of(b)), f"{len(items_of(b))} 条")

    # 6 冻结
    st, b = api.post(f"/api/v1/candidates/{cid}/freeze", {}, dev_tok)
    ok_first = st == 200 and (b.get("data") or {}).get("status") == "frozen"
    check("冻结 → frozen", ok_first, f"{st} {(b.get('data') or {}).get('status', b.get('error',''))}")
    st, b = api.post(f"/api/v1/candidates/{cid}/freeze", {}, dev_tok)
    check("重复冻结 → 409", st == 409, str(st))

    # 7 移除成员（软删除）后不可见
    st, b = api.delete(f"/api/v1/projects/{pid}/members/{dev_uid}", admin_tok)
    check("移除成员 → 200", st == 200, f"{st} {b.get('error','')}")

    # WB-02：移除成员会撤销该用户全部令牌 → 旧令牌 401 才是正确行为
    st, b = api.get(f"/api/v1/projects/{pid}", dev_tok)
    check("移除成员后旧令牌失效 → 401", st == 401, str(st))

    # 重新登录拿新令牌，验证"已无项目权限"→ 404（边界正确，不泄露存在性）
    st, b = api.post("/api/v1/auth/login", {"name": dev_name, "pass": "D2@12345"})
    dev_tok = (b.get("data") or {}).get("token", "")
    check("移除后重新登录成功", bool(dev_tok), f"len={len(dev_tok)}")
    st, b = api.get(f"/api/v1/projects/{pid}", dev_tok)
    check("新令牌访问原项目 → 404", st == 404, str(st))

    # 8 跨项目边界：再造一个项目，dev 不在其中
    pid2 = "D3" + suffix.upper()[:6]
    api.post("/api/v1/projects", {"id": pid2, "name": "D2 第二项目", "kind": "", "form": ""}, admin_tok)
    st, b = api.get(f"/api/v1/candidates?project={pid2}", dev_tok)
    check("跨项目查候选 → 404/空", st in (200, 404) and not items_of(b), f"{st}")

    # 9 审计链（由外层调用 verify-audit.py，这里只提示）
    print("-" * 70)
    bad = [r for r in results if r[0] == FAIL]
    print(f"断言 {len(results)} 条：PASS {len(results)-len(bad)} / FAIL {len(bad)}")
    if bad:
        for r in bad:
            print("  FAIL:", r[1], r[2])
        return 1
    print("D2 E2E PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
