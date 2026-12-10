#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""全路由冒烟：逐个打开 32 个页面，检查是否白屏 / 报错 / 未渲染。

做法：用带 demo 自动登录的 URL（#/login?demo=admin&redirect=<path>）打开每个路由，
用 Chrome --dump-dom 取最终 DOM，断言：
  1 #app 内有实际内容（不是空壳）
  2 没有 Vite 错误遮罩 / "页面出错了" / 典型 JS 异常文案
  3 正文长度达到阈值

前置：
  - 后端在跑（默认 127.0.0.1:18124），且存在 admin 账号，密码 = VITE_DEMO_PASS
  - dev server 在跑（默认 127.0.0.1:5173），启动时设置同一 VITE_DEMO_PASS

用法：
  python scripts/smoke-pages.py
  python scripts/smoke-pages.py --base http://127.0.0.1:5173 --limit 5
"""
import argparse
import json
import os
import re
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ROUTER = ROOT / "web" / "src" / "router" / "index.js"

BAD_MARKERS = [
    "vite-error-overlay",
    "页面出错了",
    "Cannot read propert",
    "is not a function",
    "Failed to resolve component",
    "Uncaught (in promise)",
]


def find_chrome() -> str:
    """按环境变量拼路径，避免源码出现盘符（PATH-001..006）。"""
    roots = []
    for env in ("ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"):
        v = os.environ.get(env)
        if v:
            roots.append(Path(v))
    names = [
        Path("Google/Chrome/Application/chrome.exe"),
        Path("Microsoft/Edge/Application/msedge.exe"),
    ]
    for root in roots:
        for name in names:
            cand = root / name
            if cand.exists():
                return str(cand)
    # 允许显式指定
    override = os.environ.get("CHROME_PATH")
    if override and Path(override).exists():
        return override
    raise SystemExit("找不到 Chrome/Edge：可设置环境变量 CHROME_PATH 指向浏览器可执行文件")


def routes() -> list:
    src = ROUTER.read_text(encoding="utf-8")
    out = []
    for m in re.finditer(r"path:\s*'([^']+)'[\s\S]{0,200}?meta:\s*\{\s*title:\s*'([^']*)'", src):
        path, title = m.group(1), m.group(2)
        if path.startswith("/:") or path == "/":
            continue
        out.append((path, title))
    return out


def dump_dom(chrome: str, url: str, timeout_s: int = 45) -> str:
    """Chrome 在 Windows 是 GUI 程序，管道捕获 stdout 会立即返回空，
    必须重定向到文件再读。"""
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
        profile = str(Path(td) / "p")
        out_file = Path(td) / "dom.html"
        cmd = [
            chrome, "--headless=new", "--disable-gpu", "--no-first-run",
            "--disable-extensions", "--hide-scrollbars",
            f"--user-data-dir={profile}", "--virtual-time-budget=8000",
            "--dump-dom", url,
        ]
        try:
            with out_file.open("wb") as fh:
                subprocess.run(cmd, stdout=fh, stderr=subprocess.DEVNULL, timeout=timeout_s)
        except subprocess.TimeoutExpired:
            return ""
        try:
            return out_file.read_text(encoding="utf-8", errors="replace")
        except Exception:
            return ""


def ensure_admin(api: str, db: str, invite: str, user: str, pwd: str) -> bool:
    def post(path, body):
        req = urllib.request.Request(api + path, data=json.dumps(body).encode(), method="POST",
                                     headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=15) as r:
                return json.loads(r.read().decode() or "{}")
        except urllib.error.HTTPError as e:
            try:
                return json.loads(e.read().decode() or "{}")
            except Exception:
                return {}
        except Exception:
            return {}

    r = post("/api/v1/auth/register", {"name": user, "pass": pwd, "invite": invite})
    if not r.get("ok"):
        # 已存在则继续
        pass
    # 提权 + 绑定一个项目（若存在）
    try:
        con = sqlite3.connect(db)
        con.execute("UPDATE app_user SET role='admin' WHERE username=?", (user,))
        row = con.execute("SELECT id FROM project ORDER BY id LIMIT 1").fetchone()
        if row:
            con.execute("INSERT OR IGNORE INTO project_member(id, project_id, user_id, role) "
                        "VALUES(?,?,?,'owner')", ("PM-" + user, row[0], user))
        con.commit()
        con.close()
    except Exception as e:
        print(f"  [warn] 提权失败（可能表不存在）：{e}")
    r = post("/api/v1/auth/login", {"name": user, "pass": pwd})
    return bool((r.get("data") or {}).get("token"))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default="http://127.0.0.1:5173")
    ap.add_argument("--api", default="http://127.0.0.1:18124")
    ap.add_argument("--db", default="artifacts/final/final.db")
    ap.add_argument("--invite", default=os.environ.get("AH_INVITE", "AH-FINAL-2026"))
    ap.add_argument("--user", default="admin")
    ap.add_argument("--pass", dest="pwd", default=os.environ.get("VITE_DEMO_PASS", "Smoke@12345"))
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--only", default="")
    args = ap.parse_args()

    chrome = find_chrome()
    rs = routes()
    if args.only:
        rs = [r for r in rs if args.only in r[0]]
    if args.limit:
        rs = rs[: args.limit]
    print(f"路由 {len(rs)} 个 · 浏览器 {Path(chrome).name}")

    if not ensure_admin(args.api, args.db, args.invite, args.user, args.pwd):
        print("  [warn] 无法用 admin 登录；若页面需要登录，可能会全部跳到登录页")

    ok = fail = 0
    rows = []
    for path, title in rs:
        url = f"{args.base}/#/login?demo={args.user}&redirect={urllib.parse.quote(path)}"
        # 高负载页面首次冷启动偶发拿不到 DOM：重试一次，避免假失败
        dom = dump_dom(chrome, url)
        if not dom:
            time.sleep(1.5)
            dom = dump_dom(chrome, url)
        problems = []
        if not dom:
            problems.append("DOM 为空（超时/崩溃）")
        else:
            m = re.search(r'<div id="app"[^>]*>([\s\S]*?)</body>', dom)
            inner = m.group(1) if m else ""
            text = re.sub(r"<[^>]+>", "", inner)
            text = re.sub(r"\s+", "", text)
            if len(text) < 80:  # 登录/注册页正文本来就短（实测 118）
                problems.append(f"正文过短({len(text)})")
            for mk in BAD_MARKERS:
                if mk in dom:
                    problems.append(f"含异常标记「{mk}」")
        status = "PASS" if not problems else "FAIL"
        if problems:
            fail += 1
        else:
            ok += 1
        rows.append((status, path, title, "; ".join(problems)))
        print(f"  [{status}] {path:24} {title:14} {'; '.join(problems)}")
        time.sleep(0.2)

    print("-" * 78)
    print(f"页面 {len(rs)} 个：PASS {ok} / FAIL {fail}")
    out = ROOT / "artifacts" / "smoke" / "pages.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({"ok": ok, "fail": fail, "rows": rows}, ensure_ascii=False, indent=1), encoding="utf-8")
    print(f"明细：{out.relative_to(ROOT).as_posix()}")
    return 0 if fail == 0 else 1


if __name__ == "__main__":
    import urllib.parse  # noqa: E402  (用于 quote)
    sys.exit(main())
