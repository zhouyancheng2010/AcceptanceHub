#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""探针：发一次真实请求，把「请求 + 响应 + 哈希 + 时间」原样落成证据。

目的：**调试与测试不允许瞎猜**。任何"通过/不通过"的结论，都必须能指向
一条本工具产出的证据记录（谁、何时、发了什么、收到什么、身体哈希）。

用法：
  # 单次探测（默认写进 artifacts/evidence/probe-<日期>.jsonl）
  python scripts/probe.py GET  http://127.0.0.1:18124/api/v1/health

  # 带令牌与断言（断言失败也记账，退出码 1）
  python scripts/probe.py POST http://127.0.0.1:18124/api/v1/auth/login \\
      --json '{"name":"admin","pass":"293930"}' \\
      --expect-status 200 --expect-json-path data.token --out artifacts/evidence/login.jsonl

  # 从文件读请求体 / 保存响应体原件
  python scripts/probe.py POST http://.../orders --body-file req.json --save-body resp.bin

证据记录字段（每条一行 JSON）：
  at, method, url, req_headers(脱敏), req_body_sha256, status, resp_headers, resp_sha256,
  resp_body_preview(<=2KB), duration_ms, expect(结果), ok
"""
import argparse
import hashlib
import re
import json
import os
import ssl
import sys
import time
import urllib.error
import urllib.request
from datetime import datetime, timezone
from pathlib import Path

SENSITIVE = ("authorization", "cookie", "set-cookie", "token", "password", "pass",
             "api-key", "apikey", "x-api-key", "secret", "auth", "session")


def now_iso():
    return datetime.now(timezone.utc).astimezone().isoformat(timespec="seconds")


def redact(headers):
    out = {}
    for k, v in headers.items():
        if any(s in k.lower() for s in SENSITIVE):
            out[k] = "<redacted len=%d>" % len(str(v))
        else:
            out[k] = v
    return out


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


TOKENISH = re.compile(r'("?(?:token|access_token|refresh_token|pass|password|secret|api[-_]?key)"?\s*[:=]\s*)("[^"]{4,}"|[A-Za-z0-9._\-]{16,})', re.I)


def redact_body(text: str) -> str:
    """把响应体里的令牌/口令值替换为 <redacted>，避免证据文件泄露凭证（WB5-CHK-25）"""
    return TOKENISH.sub(lambda m: m.group(1) + '"<redacted>"', text)


def get_json_path(obj, path):
    cur = obj
    for part in path.split("."):
        if isinstance(cur, dict):
            if part not in cur:
                return None, False
            cur = cur[part]
        elif isinstance(cur, list):
            try:
                cur = cur[int(part)]
            except Exception:
                return None, False
        else:
            return None, False
    return cur, True


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("method")
    ap.add_argument("url")
    ap.add_argument("--json", help="JSON 请求体（字符串）")
    ap.add_argument("--body-file", help="请求体文件")
    ap.add_argument("--header", action="append", default=[], help="额外请求头 k:v，可多次")
    ap.add_argument("--token", help="Bearer 令牌（会自动加 Authorization，并脱敏存档）")
    ap.add_argument("--timeout", type=float, default=20)
    ap.add_argument("--insecure", action="store_true", help="忽略 TLS 证书（自签名环境）")
    ap.add_argument("--expect-status", type=int, action="append", default=[], help="期望状态码，可多次")
    ap.add_argument("--expect-json-path", action="append", default=[], help="期望存在的 JSON 路径，可多次")
    ap.add_argument("--save-body", help="把响应体原件保存到该路径")
    ap.add_argument("--out", default="", help="证据 JSONL 输出路径")
    ap.add_argument("--tag", default="", help="给这条证据打个标签（如 BB4-01）")
    args = ap.parse_args()

    headers = {"User-Agent": "accepthub-probe/1.0"}
    body = None
    if args.body_file:
        body = Path(args.body_file).read_bytes()
        headers.setdefault("Content-Type", "application/octet-stream")
    if args.json is not None:
        body = args.json.encode("utf-8")
        headers["Content-Type"] = "application/json"
    for h in args.header:
        if ":" in h:
            k, v = h.split(":", 1)
            headers[k.strip()] = v.strip()
    if args.token:
        headers["Authorization"] = "Bearer " + args.token

    ctx = ssl._create_unverified_context() if args.insecure else None
    req = urllib.request.Request(args.url, data=body, method=args.method.upper(), headers=headers)

    t0 = time.perf_counter()
    status = None
    resp_headers = {}
    resp_body = b""
    err = ""
    try:
        with urllib.request.urlopen(req, timeout=args.timeout, context=ctx) as resp:
            status = resp.status
            resp_headers = dict(resp.headers.items())
            resp_body = resp.read()
    except urllib.error.HTTPError as e:
        status = e.code
        resp_headers = dict(e.headers.items()) if e.headers else {}
        resp_body = e.read() if e else b""
    except Exception as e:
        err = f"{type(e).__name__}: {e}"
    duration_ms = round((time.perf_counter() - t0) * 1000, 1)

    expect_ok = True
    expect_detail = []
    if args.expect_status:
        hit = status in args.expect_status
        expect_ok = expect_ok and hit
        expect_detail.append(f"status {status} in {args.expect_status}: {hit}")
    if args.expect_json_path:
        try:
            parsed = json.loads(resp_body.decode("utf-8", "replace") or "{}")
        except Exception:
            parsed = None
        for p in args.expect_json_path:
            val, found = get_json_path(parsed, p) if parsed is not None else (None, False)
            expect_ok = expect_ok and found
            expect_detail.append(f"json {p}: {'found' if found else 'missing'}")

    if args.save_body:
        Path(args.save_body).parent.mkdir(parents=True, exist_ok=True)
        Path(args.save_body).write_bytes(resp_body)

    rec = {
        "at": now_iso(),
        "tag": args.tag,
        "method": args.method.upper(),
        "url": args.url,
        "req_headers": redact(headers),
        "req_body_sha256": sha256_bytes(body) if body else "",
        "status": status,
        "resp_headers": redact(resp_headers),
        "resp_sha256": sha256_bytes(resp_body) if resp_body else "",
        "resp_bytes": len(resp_body),
        "resp_body_preview": redact_body(resp_body.decode("utf-8", "replace"))[:2048],
        "duration_ms": duration_ms,
        "error": err,
        "expect": expect_detail,
        "ok": bool(status is not None and expect_ok and not err),
    }

    out = Path(args.out) if args.out else Path("artifacts/evidence") / f"probe-{datetime.now():%Y%m%d}.jsonl"
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("a", encoding="utf-8") as f:
        f.write(json.dumps(rec, ensure_ascii=False) + "\n")

    print(f"{rec['method']} {rec['url']}")
    print(f"  -> status={status}  {duration_ms}ms  bytes={len(resp_body)}  sha256={rec['resp_sha256'][:16]}…")
    if expect_detail:
        for d in expect_detail:
            print("  expect:", d)
    if err:
        print("  error:", err)
    print(f"  evidence: {out}")
    return 0 if rec["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
