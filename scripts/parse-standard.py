#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把企业级开发标准 Markdown 解析成结构化条款库（JSON）。

用途：前端"标准包"页现在只有 10 条手写条款，真实标准里有几百条四级条款。
本脚本按标题层级切分，生成 web/src/data/clauses.generated.json 供前端检索。

只依赖标准库；路径相对仓库根；不联网。
用法：python scripts/parse-standard.py [--check]
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STANDARD = ROOT / "docs" / "企业级开发标准_V1.0.0.md"
OUT = ROOT / "web" / "src" / "data" / "clauses.generated.json"

HEADING = re.compile(r"^(#{1,4})\s+(.*)$")
# 条款号：§2.2.1 / 2.2.1 / 附录编号 SEC-001
SECTION_NO = re.compile(r"^§?\s*(\d+(?:\.\d+){0,3})\s*[、.．]?\s*(.*)$")
APPENDIX_NO = re.compile(r"\b([A-Z]{2,5}-\d{3})\b")

# 级别判定（宁严勿松：出现"必须/禁止"即强制）
STRONG = ("必须", "禁止", "不得", "严禁")
SHOULD = ("应", "建议", "宜")
CODE_FENCE = re.compile(r"^```")


def level_of(text: str) -> str:
    if any(k in text for k in STRONG):
        return "强制"
    if any(k in text for k in SHOULD):
        return "建议"
    return "参考"


def method_of(text: str) -> str:
    """判定方式：能自动判的给自动，需要人做的给任务，其余人工。"""
    if re.search(r"(脚本|校验|检查|扫描|断言|门禁|grep|命令)", text):
        return "自动"
    if re.search(r"(用例|操作|点击|打开|上传|任务|演练)", text):
        return "任务"
    return "人工"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="只统计不写文件")
    args = ap.parse_args()

    if not STANDARD.exists():
        print(f"PARSE FAILED: 找不到标准文件 {STANDARD.relative_to(ROOT)}")
        return 1

    raw = STANDARD.read_text(encoding="utf-8")
    lines = raw.splitlines()
    sha = hashlib.sha256(raw.encode("utf-8")).hexdigest()

    clauses = []
    stack = []  # [(depth, title)]
    cur = None
    in_fence = False

    def flush():
        nonlocal cur
        if not cur:
            return
        body = "\n".join(cur["body"]).strip()
        if not body:
            cur = None
            return
        path_titles = [t for _, t in stack]
        cur["path"] = " / ".join(path_titles[1:]) if len(path_titles) > 1 else (path_titles[0] if path_titles else "")
        cur["level"] = level_of(cur["title"] + "\n" + body)
        cur["method"] = method_of(body)
        app = APPENDIX_NO.findall(cur["title"] + " " + body)
        cur["appendix"] = app[:3]
        # 模块 = 顶层章节标题（去掉编号），例如「功能与 UI 设计」「测试、验收与门禁」
        # 模块取二级标题（## 2. 功能与 UI 设计 这种），没有二级才退回一级
        top = path_titles[1] if len(path_titles) > 1 else (path_titles[0] if path_titles else "未分章")
        cur["module"] = SECTION_NO.sub(r"\2", top).strip() or top
        # 附录域（API/ARCH/DATA/DEP/OPS/PERF/REL/SEC/TEST/UI）：有则取第一个
        cur["domain"] = app[0].split("-")[0] if app else ""
        # 正文去掉代码块内容（保留标记），便于检索与展示
        cur["body"] = body
        cur.pop("body_lines", None)
        clauses.append(cur)
        cur = None

    section_counter = {}

    for i, line in enumerate(lines, 1):
        if CODE_FENCE.match(line.strip()):
            in_fence = not in_fence
            if cur:
                cur["body"].append(line)
            continue

        m = HEADING.match(line)
        if m and not in_fence:
            depth = len(m.group(1))
            title = m.group(2).strip()
            flush()
            # 维护标题栈
            while stack and stack[-1][0] >= depth:
                stack.pop()
            stack.append((depth, title))

            # 只收 depth>=3 的条目作为"可执行条款"（二级是章节，太粗）
            if depth >= 3:
                sec = SECTION_NO.match(title)
                parent_no = None
                for d, t in reversed(stack[:-1]):
                    mm = SECTION_NO.match(t)
                    if mm:
                        parent_no = mm.group(1)
                        break
                if sec:
                    cid = "§" + sec.group(1)
                    name = sec.group(2).strip() or title
                else:
                    # 无编号：用父编号 + 序号生成稳定 ID
                    base = parent_no or "x"
                    section_counter[base] = section_counter.get(base, 0) + 1
                    cid = f"§{base}.{section_counter[base]}"
                    name = title
                cur = {
                    "id": cid,
                    "title": name,
                    "depth": depth,
                    "line": i,
                    "body_lines": [],
                    "body": [],
                }
            continue

        if cur is not None:
            cur["body"].append(line)

    flush()

    # 只看有实质内容的（去掉纯目录/续表）
    clauses = [c for c in clauses if len(c["body"]) >= 20]
    for c in clauses:
        c.pop("depth", None)
        c.pop("body_lines", None)

    stats = {
        "total": len(clauses),
        "strong": sum(1 for c in clauses if c["level"] == "强制"),
        "should": sum(1 for c in clauses if c["level"] == "建议"),
        "auto": sum(1 for c in clauses if c["method"] == "自动"),
        "task": sum(1 for c in clauses if c["method"] == "任务"),
    }
    print(f"条款总数 {stats['total']}｜强制 {stats['strong']}｜建议 {stats['should']}｜自动可判 {stats['auto']}｜任务可判 {stats['task']}")

    if args.check:
        return 0

    payload = {
        "source": "docs/企业级开发标准_V1.0.0.md",
        "sha256": sha,
        "parsed_at": "2026-12-08",
        "stats": stats,
        "clauses": clauses,
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(payload, ensure_ascii=False, indent=1), encoding="utf-8")
    print(f"已写入 {OUT.relative_to(ROOT)}（{OUT.stat().st_size / 1024:.0f} KB）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
