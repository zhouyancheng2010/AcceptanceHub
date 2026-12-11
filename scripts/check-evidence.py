#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""证据门禁（标准 §15）：任何"通过/已修复"的结论必须附可复核证据。

用法：
  python scripts/check-evidence.py --findings artifacts/findings/bb4.json
  python scripts/check-evidence.py --findings a.json b.json --json
  python scripts/check-evidence.py --evidence artifacts/evidence/*.jsonl   # 只校验探针记录

判定规则（逐条）：
  每条 finding 至少要有：
    - evidence.command 或 evidence.request（怎么复现的）
    - evidence.output 或 evidence.response_status+response_body（看到什么）
    - evidence.at（什么时候）
  若 verified=true，还必须有 evidence.hash 或 evidence.file（可复算/可定位的原件）
  未验证项（verified=false）必须显式在 report 里标注（本脚本只检查字段完整性）

退出码：0 = 全部有证据；1 = 有 finding 缺证据（阻断）
"""
import argparse
import json
import sys
from pathlib import Path

REQUIRED_ANY = [
    (["command", "request", "reproduce", "cmd"], "复现方式（命令或请求）"),
    (["output", "response", "actual", "response_body"], "实际看到的输出/响应"),
    (["at", "time", "timestamp", "collected_at"], "采集时间"),
]
STRONG = [["hash", "sha256", "file", "evidence_file", "capture"]]


def flat(obj, prefix=""):
    """把嵌套 dict 拍平为 key->value（只取标量）。"""
    out = {}
    if isinstance(obj, dict):
        for k, v in obj.items():
            key = f"{prefix}{k}"
            if isinstance(v, (str, int, float, bool)):
                out[key.lower()] = v
            elif isinstance(v, list) and v and all(isinstance(x, str) for x in v):
                out[key.lower()] = " ".join(v)
            elif isinstance(v, dict):
                out.update(flat(v, key + "."))
    return out


def has_any(keys, names):
    for k in keys:
        leaf = k.split(".")[-1]
        if leaf in names and str(keys[k]).strip():
            return True
    return False


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--findings", nargs="*", default=[])
    ap.add_argument("--evidence", nargs="*", default=[], help="探针 JSONL 文件")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    problems = []
    checked = 0

    # ---- 1) findings 类（黑盒/白盒报告）----
    for f in args.findings:
        p = Path(f)
        if not p.exists():
            problems.append(f"{f}: 文件不存在")
            continue
        try:
            data = json.loads(p.read_text(encoding="utf-8-sig"))
        except Exception as e:
            problems.append(f"{f}: JSON 解析失败（{e}）")
            continue
        items = data if isinstance(data, list) else data.get("items") or data.get("findings") or []
        for i, it in enumerate(items, 1):
            checked += 1
            fid = it.get("id") or f"{p.name}#{i}"
            ev = it.get("evidence")
            merged = {}
            merged.update(flat({k: v for k, v in it.items() if k != "evidence"}))
            if isinstance(ev, dict):
                merged.update(flat(ev))
            elif isinstance(ev, str) and ev.strip():
                merged["evidence.text"] = ev
            elif isinstance(ev, list):
                joined = " ".join(str(x) for x in ev if str(x).strip())
                if joined.strip():
                    merged["evidence.list"] = joined

            for names, label in REQUIRED_ANY:
                if not has_any(merged, names):
                    problems.append(f"{fid}: 缺「{label}」")

            verified = it.get("verified", it.get("status") == "PASS")
            if verified is True and not has_any(merged, STRONG[0]):
                problems.append(f"{fid}: 标记为已验证，但没有 hash/file 等可复算原件")

    # ---- 2) 探针 JSONL ----
    for f in args.evidence:
        p = Path(f)
        if not p.exists():
            problems.append(f"{f}: 证据文件不存在")
            continue
        for ln, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
            if not line.strip():
                continue
            checked += 1
            try:
                rec = json.loads(line)
            except Exception:
                problems.append(f"{f}:{ln}: 不是合法 JSONL")
                continue
            for k in ("at", "method", "url", "status"):
                if k not in rec:
                    problems.append(f"{f}:{ln}: 探针记录缺字段 {k}")
            if not rec.get("resp_sha256") and rec.get("status") is not None and rec.get("status") < 400:
                problems.append(f"{f}:{ln}: 有响应但缺 resp_sha256（无法复算）")

    # ---- 汇总 ----
    ok = not problems
    if args.json:
        print(json.dumps({"ok": ok, "checked": checked, "problems": problems[:50]}, ensure_ascii=False, indent=1))
    else:
        print(f"证据门禁（标准 §15）· 检查 {checked} 条")
        if problems:
            print(f"\nEVIDENCE FAILED: {len(problems)} 处缺证据")
            for p in problems[:20]:
                print("  -", p)
            if len(problems) > 20:
                print(f"  … 其余 {len(problems)-20} 处")
        else:
            print("EVIDENCE PASSED（每条结论都有复现方式 / 实际输出 / 时间，已验证项还有可复算原件）")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
