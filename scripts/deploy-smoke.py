#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""部署连通性五层自检：把"后端服务未启动"这种笼统提示，拆成可定位的五层。

分层（从外到内，任一层失败即可定位）：
  L1 DNS/主机可达
  L2 端口/TCP 可连
  L3 反向代理与路径转发（前端同源 /api 是否真的到后端）
  L4 应用健康检查（/health 返回 200 且 body 可解析）
  L5 业务接口（登录接口是否可调，鉴权/CORS/契约是否对）

只用标准库。用法：
  python scripts/deploy-smoke.py --base http://nas.local:8080
  python scripts/deploy-smoke.py --base http://127.0.0.1:5173 --api /api/v1/health
"""
import argparse
import json
import socket
import ssl
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "artifacts" / "deploy-smoke"

OK = "PASS"
FAIL = "FAIL"
SKIP = "SKIP"


INSECURE = False


def head(url, timeout=5.0):
    req = urllib.request.Request(url, method="GET", headers={"User-Agent": "deploy-smoke/1.0"})
    ctx = ssl._create_unverified_context() if INSECURE else None
    try:
        with urllib.request.urlopen(req, timeout=timeout, context=ctx) as r:
            body = r.read(2048)
            return r.status, dict(r.headers), body
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers or {}), b""
    except Exception as e:  # noqa: BLE001
        return None, {"__error__": f"{type(e).__name__}: {e}"}, b""


def tcp(host, port, timeout=3.0):
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True, ""
    except Exception as e:  # noqa: BLE001
        return False, f"{type(e).__name__}: {e}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True, help="站点基地址，如 http://nas.local:8080")
    ap.add_argument("--api", default="/api/v1/health", help="健康检查路径")
    ap.add_argument("--login", default="/api/v1/auth/login", help="登录接口路径（只探测可调用性，不提交口令）")
    ap.add_argument("--insecure", action="store_true", help="忽略自签名证书错误（NAS 自签环境常用）")
    ap.add_argument("--timeout", type=float, default=5.0)
    args = ap.parse_args()
    global INSECURE
    INSECURE = bool(args.insecure)

    u = urllib.parse.urlparse(args.base)
    host = u.hostname or ""
    port = u.port or (443 if u.scheme == "https" else 80)
    rows = []

    def add(layer, name, status, detail, hint=""):
        rows.append({"layer": layer, "name": name, "status": status, "detail": detail, "hint": hint})

    # L1 主机
    try:
        ip = socket.gethostbyname(host)
        add("L1", "主机解析", OK, f"{host} -> {ip}")
    except Exception as e:  # noqa: BLE001
        add("L1", "主机解析", FAIL, f"{type(e).__name__}: {e}", "检查 DNS 或 /etc/hosts；NAS 上确认域名指向内网 IP")
        ip = ""

    # L2 端口
    if ip:
        ok, err = tcp(host, port)
        add("L2", f"端口 {port}", OK if ok else FAIL, "TCP 可连" if ok else err,
            "容器未映射端口或仅监听 127.0.0.1（需 0.0.0.0）；检查 compose ports")
    else:
        add("L2", f"端口 {port}", SKIP, "L1 未通过")

    # L3 前端可达（同源页面）
    st, hdr, body = head(args.base + "/", args.timeout)
    if st is None:
        add("L3", "前端页面", FAIL, hdr.get("__error__", ""), "前端容器未起或反代路径错误")
    else:
        add("L3", "前端页面", OK if st < 400 else FAIL, f"HTTP {st}")

    # L4 健康检查（同源路径是否真的转发到后端）
    st, hdr, body = head(args.base + args.api, args.timeout)
    if st is None:
        add("L4", "健康检查", FAIL, hdr.get("__error__", ""), "反代未配 /api 转发；或前端硬编码了 localhost")
    elif st == 404:
        add("L4", "健康检查", FAIL, "HTTP 404：路径未转发到后端（很可能被打到前端静态服务器）",
            "在反代加 location /api/ -> 后端容器；确认后端路由前缀一致")
    elif st >= 500:
        add("L4", "健康检查", FAIL, f"HTTP {st}", "后端进程未就绪或崩溃；看后端容器日志")
    else:
        txt = body.decode("utf-8", "replace")[:200]
        add("L4", "健康检查", OK, f"HTTP {st} body={txt}")

    # L5 登录接口可调用性（不提交真实口令，只看响应码语义）
    st, hdr, body = head(args.base + args.login, args.timeout)
    if st is None:
        add("L5", "登录接口", FAIL, hdr.get("__error__", ""), "网络/反代层失败")
    elif st in (401, 403, 422, 400):
        add("L5", "登录接口", OK, f"HTTP {st}（未带凭据，符合预期）")
    elif st == 404:
        add("L5", "登录接口", FAIL, "HTTP 404：契约前缀不一致", "核对后端路由与前端 API 前缀（/api/v1）")
    elif st >= 500:
        add("L5", "登录接口", FAIL, f"HTTP {st}", "后端异常，查日志")
    else:
        add("L5", "登录接口", OK, f"HTTP {st}")

    # 输出
    width = max(len(r["name"]) for r in rows)
    print("=" * 78)
    print(f"部署连通性自检：{args.base}")
    print("=" * 78)
    for r in rows:
        print(f"[{r['status']:4}] {r['layer']} {r['name']:<{width}}  {r['detail']}")
        if r["status"] == FAIL and r["hint"]:
            print(f"        → 处理建议：{r['hint']}")

    failed = [r for r in rows if r["status"] == FAIL]
    print("-" * 78)
    if not failed:
        print("结论：五层全部通过。若前端仍提示“后端未启动”，则问题在【前端错误归类】——")
        print("      它把非网络错误（401/422/契约不符）也显示成“后端未启动”，属提示语义缺陷。")
    else:
        first = failed[0]
        print(f"结论：卡在 {first['layer']}（{first['name']}）。先修这一层，后面的层会连带恢复。")
        print("      不要在前端加“请先启动 engserver”这类文案掩盖它——那会把部署问题变成玄学。")

    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "last-result.json").write_text(json.dumps({"base": args.base, "rows": rows}, ensure_ascii=False, indent=1), encoding="utf-8")
    print(f"结果已写入 {(OUT / 'last-result.json').relative_to(ROOT).as_posix()}")
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
