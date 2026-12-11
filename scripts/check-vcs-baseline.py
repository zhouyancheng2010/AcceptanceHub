#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""版本控制基线门禁（标准 §14）。

检查一个项目是否"可回退、可追溯"：
  14.1 已初始化本地仓库（.git）+ 至少一次提交 + .gitignore 覆盖必需项
  14.2 工作区干净（--allow-dirty 时只警告）
  14.3 交付可追溯：build.json 的 build_id 以 git 短哈希开头；有对应 tag（缺 tag 只警告）
  14.4 已发布 tag 可 checkout（抽样验证 tag 指向真实提交）
  14.5 未把密钥/数据库/构建产物纳入版本库

用法：
  python scripts/check-vcs-baseline.py
  python scripts/check-vcs-baseline.py --allow-dirty     # 开发中自检
  python scripts/check-vcs-baseline.py --json

退出码：0 = PASSED；1 = FAILED（阻断交付）
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

REQUIRED_IGNORE = ["node_modules", "artifacts", "dist", "build"]
FORBIDDEN_TRACKED = [
    (r"\.db$", "数据库文件"),
    (r"\.db-wal$", "SQLite WAL"),
    (r"\.db-shm$", "SQLite SHM"),
    (r"(^|/)\.env$", "环境变量文件"),
    (r"\.pem$", "私钥/证书"),
    (r"\.pfx$", "代码签名证书"),
    (r"(^|/)node_modules/", "依赖目录"),
    (r"(^|/)server/build/", "构建产物"),
    (r"(^|/)web/dist/", "前端构建产物"),
]


def sh(args):
    try:
        p = subprocess.run(args, cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
        return p.returncode, p.stdout.strip(), p.stderr.strip()
    except Exception as e:
        return 1, "", str(e)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--allow-dirty", action="store_true", help="工作区不干净只警告")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    results = []

    def check(name, ok, detail="", warn_only=False):
        level = "PASS" if ok else ("WARN" if warn_only else "FAIL")
        results.append({"check": name, "level": level, "detail": detail})
        return ok

    # ---- 14.1 仓库存在 + 有提交 ----
    rc, out, _ = sh(["git", "rev-parse", "--is-inside-work-tree"])
    check("14.1 已初始化本地仓库", rc == 0 and out == "true", out)

    rc, out, _ = sh(["git", "log", "-1", "--format=%h %s"])
    check("14.1 至少一次提交", rc == 0 and bool(out), out[:80])

    gitignore = ROOT / ".gitignore"
    if gitignore.exists():
        text = gitignore.read_text(encoding="utf-8", errors="ignore")
        missing = [k for k in REQUIRED_IGNORE if k not in text]
        check("14.1 .gitignore 覆盖必需项", not missing,
              "缺: " + ", ".join(missing) if missing else "node_modules/artifacts/dist/build 均已忽略")
    else:
        check("14.1 .gitignore 存在", False, "缺少 .gitignore")

    # ---- 14.2 工作区干净 ----
    rc, out, _ = sh(["git", "status", "--porcelain"])
    dirty = [l for l in out.splitlines() if l.strip()]
    check("14.2 工作区干净", not dirty, f"{len(dirty)} 个未提交变更" if dirty else "clean",
          warn_only=args.allow_dirty)

    # ---- 14.3 可追溯：build_id 以 git 短哈希开头 + tag ----
    build_json = ROOT / "artifacts" / "build" / "build.json"
    if build_json.exists():
        try:
            bid = json.loads(build_json.read_text(encoding="utf-8-sig")).get("build_id", "")
        except Exception:
            bid = ""
        if bid:
            # build_id 形如 <git 短哈希>-<时间戳>；必须能对应到一个真实提交，且该提交是 HEAD 的祖先
            short = bid.split("-")[0]
            rc, full, _ = sh(["git", "rev-parse", "--verify", short + "^{commit}"])
            if rc != 0 or not full:
                check("14.3 build_id 可追到提交", False,
                      f"build_id={bid} 的前缀 {short} 不对应任何提交（疑似捏造）")
            else:
                rc2, _, _ = sh(["git", "merge-base", "--is-ancestor", full, "HEAD"])
                check("14.3 build_id 可追到提交", rc2 == 0,
                      f"build_id={bid} → commit {short}，是 HEAD 的祖先: {rc2 == 0}")

            rc, tags, _ = sh(["git", "tag", "--list", f"release-{bid}"])
            check(f"14.3 已打 release tag", bool(tags.strip()), tags.strip() or f"缺 tag: release-{bid}",
                  warn_only=True)
        else:
            check("14.3 build.json 含 build_id", False, "build.json 里没有 build_id")
    else:
        check("14.3 存在构建记录", False, "缺少 artifacts/build/build.json（先跑 build-all）", warn_only=True)

    # ---- 14.4 tag 指向真实提交 ----
    rc, tags, _ = sh(["git", "tag", "--list", "release-*"])
    tag_list = [t for t in tags.splitlines() if t.strip()]
    if tag_list:
        bad = []
        for t in tag_list[:10]:
            rc, sha, _ = sh(["git", "rev-parse", "--verify", f"{t}^{{commit}}"])
            if rc != 0 or not sha:
                bad.append(t)
        check("14.4 发布 tag 可解析到提交", not bad,
              "异常: " + ", ".join(bad) if bad else f"{len(tag_list)} 个 tag 全部可解析")
    else:
        check("14.4 存在发布 tag", False, "还没有 release-* tag（首次发布时创建）", warn_only=True)

    # ---- 14.5 版本库不含禁止内容 ----
    rc, tracked, _ = sh(["git", "ls-files"])
    import re
    hits = []
    for line in tracked.splitlines():
        for pat, label in FORBIDDEN_TRACKED:
            if re.search(pat, line):
                hits.append(f"{line}（{label}）")
                break
    check("14.5 版本库不含密钥/数据库/构建产物", not hits,
          ("; ".join(hits[:5]) + (f" …共 {len(hits)} 个" if len(hits) > 5 else "")) if hits else "clean")

    # ---- 汇总 ----
    fails = [r for r in results if r["level"] == "FAIL"]
    warns = [r for r in results if r["level"] == "WARN"]

    if args.json:
        print(json.dumps({"ok": not fails, "results": results}, ensure_ascii=False, indent=1))
    else:
        print(f"版本控制基线（标准 §14）· 检查 {len(results)} 项\n")
        for r in results:
            mark = {"PASS": "[PASS]", "WARN": "[WARN]", "FAIL": "[FAIL]"}[r["level"]]
            print(f"{mark} {r['check']:<34} {r['detail']}")
        print()
        if fails:
            print(f"VCS BASELINE FAILED: {len(fails)} 项失败（阻断交付）")
        elif warns:
            print(f"VCS BASELINE PASSED（含 {len(warns)} 项警告）")
        else:
            print("VCS BASELINE PASSED")
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
