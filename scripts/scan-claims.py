#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""承诺核验扫描器（CLM 扫描）。

作用：从一个**前端构建产物目录**里，把"产品对用户承诺过的事"抽出来，
形成可对账的承诺清单。核心判定四类（标准 §5.4 CLM）：

  CLM-1 空头承诺：文案/控件存在，但对应接口或行为不存在
  CLM-2 失效承诺：控件存在，点击/调用后无行为或报错
  CLM-3 文案错位：文案描述与真实行为不一致
  CLM-4 无证据承诺：行为存在但无可复核证据

本脚本负责机器可判的部分（CLM-1 的前半、自述缺口、接口差集），
其余交给人工/对账清单（docs/完整性基线_*.csv）逐条回填。

用法：
  python scripts/scan-claims.py --dist apps/web/dist
  python scripts/scan-claims.py --dist dist --out artifacts
  python scripts/scan-claims.py --dist dist --routes routes.txt   # 做接口差集

只依赖 Python 3 标准库；不联网、不读源码、只读构建产物（符合 §11 黑盒不读实现）。
"""
import argparse
import json
import re
import sys
from datetime import datetime, timezone
from pathlib import Path

# ---------------------------------------------------------------- 词表

# 自述缺口：开发者自己写了"没做"，这是最高价值的信号
GAP_MARKERS = [
    "未实现", "未支持", "暂不支持", "暂不", "暂未", "敬请期待", "规划中",
    "即将上线", "即将推出", "后续版本", "尚未", "待实现", "暂无", "仅支持",
    "不支持", "尚未提供", "正在开发", "开发中", "TODO", "FIXME", "占位",
]

# 承诺性动词：出现即视为"对用户承诺了一件事"
CLAIM_VERBS = [
    "支持", "自动", "监控", "监听", "同步", "导入", "导出", "备份", "恢复",
    "重置", "定时", "批量", "上传", "下载", "预览", "记住", "忘记", "锁定",
    "超时", "审计", "告警", "通知", "离线", "加密", "去重", "续传", "断点",
    "草稿", "撤销", "快捷键", "多语言", "深色", "无障碍", "分页", "排序",
    "筛选", "收藏", "分享", "打印", "扫码", "实名", "绑定", "解绑", "注销",
]

# 状态类文案：用于四态覆盖检查（§5.1 L4 不允许只做正常态）
STATE_WORDS = ["加载中", "暂无数据", "空空如也", "重试", "无权限", "超时", "失败", "错误"]

# 指令类文案：低价值，但能暴露"承诺的操作流程"
INSTRUCTION_WORDS = ["请", "点击", "选择", "输入", "拖拽", "粘贴", "填写"]

# 第三方组件库的中性文案（Element Plus 等），不算产品承诺
VENDOR_NOISE = {
    "面包屑", "颜色选择器", "确定", "取消", "清空", "此刻", "今天", "已选日期",
    "选择日期", "选择时间", "开始日期", "结束日期", "选择月份", "选择年份",
    "选择季度", "透明度", "色相", "饱和度", "明度", "使用方向键与 Enter 键可选择",
}

CJK = re.compile(r"[\u4e00-\u9fff]")
API_PAT = re.compile(r"""["'`](/api/[^"'`\s]{1,90})["'`]""")
LIT_DQ = re.compile(r'"([^"\\\n]{2,300})"')
LIT_SQ = re.compile(r"'([^'\\\n]{2,300})'")
LIT_BT = re.compile(r"`([^`\\]{2,400})`")
TPL_EXPR = re.compile(r"\$\{[^{}]*\}")


def is_vendor(text, strict):
    if not strict:
        return False
    for v in VENDOR_NOISE:
        if text.startswith(v) or text == v:
            return True
    # Element Plus 的键盘提示句式
    if "Enter 键" in text or "方向键" in text:
        return True
    return False


def classify(text):
    for g in GAP_MARKERS:
        if g in text:
            return "自述缺口"
    # 正文/题库/范文类内容不是界面承诺：多个句末标点，或明显长句
    if len(text) > 60 or sum(text.count(c) for c in "。！？；") >= 2:
        return "正文"
    for v in CLAIM_VERBS:
        if v in text:
            return "能力承诺"
    for s in STATE_WORDS:
        if s in text:
            return "状态文案"
    for i in INSTRUCTION_WORDS:
        if text.startswith(i) or ("，" + i) in text:
            return "操作指引"
    return "界面文案"


def severity_of(cat, text):
    if cat == "自述缺口":
        return "P0"
    if cat == "能力承诺":
        return "P1"
    if cat == "状态文案":
        return "P2"
    return "P3"


def extract_strings(js_text):
    """抽取三类字符串字面量，去重后返回。"""
    out = set()
    for m in LIT_DQ.finditer(js_text):
        out.add(m.group(1))
    for m in LIT_SQ.finditer(js_text):
        out.add(m.group(1))
    for m in LIT_BT.finditer(js_text):
        s = TPL_EXPR.sub("{…}", m.group(1))
        out.add(s)
    return out


def scan_file(path, strict_vendor):
    try:
        text = path.read_text(encoding="utf-8", errors="ignore")
    except OSError:
        return [], []
    if len(text) > 40 * 1024 * 1024:  # 单文件上限，防内存爆
        return [], []
    text = re.sub(r"//# sourceMappingURL=.*", "", text)
    strings = extract_strings(text)
    items = []
    for s in strings:
        s = s.strip()
        if not (2 <= len(s) <= 200):
            continue
        if not CJK.search(s):
            continue
        if is_vendor(s, strict_vendor):
            continue
        items.append(s)
    apis = API_PAT.findall(text)
    return items, apis


def find_dist(candidates):
    for c in candidates:
        p = Path(c)
        if p.is_dir() and any(x.suffix in (".js", ".html") for x in p.rglob("*") if x.is_file()):
            return p
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dist", default="", help="前端构建产物目录（含 index.html 与 assets/*.js）")
    ap.add_argument("--out", default="artifacts", help="输出目录")
    ap.add_argument("--routes", default="", help="后端路由清单文件（每行一个 /api/...），用于接口差集")
    ap.add_argument("--keep-vendor", action="store_true", help="保留第三方组件库文案（噪声大，默认过滤）")
    ap.add_argument("--top", type=int, default=60, help="Markdown 每类最多输出条数")
    ap.add_argument("--data-threshold", type=int, default=3000,
                    help="单文件 CJK 字符串超过该数视为数据文件（词库/语料），整文件跳过")
    ap.add_argument("--include-labels", action="store_true", help="连 P3 界面文案一起输出（噪声大）")
    args = ap.parse_args()

    dist = Path(args.dist) if args.dist else find_dist(
        ["apps/web/dist", "web/dist", "frontend/dist", "dist", "deploy/nas/web", "apps/desktop/app/dist"])
    if not dist or not dist.is_dir():
        print("SCAN FAILED: 找不到前端构建产物目录，请用 --dist 指定（应包含 index.html 与 assets/*.js）")
        return 2

    files = [p for p in sorted(dist.rglob("*")) if p.is_file() and p.suffix in (".js", ".mjs", ".html", ".json")]
    if not files:
        print(f"SCAN FAILED: {dist} 下没有 .js/.html 产物")
        return 2

    strict_vendor = not args.keep_vendor
    seen, claims, api_hits = {}, [], {}
    skipped_data = []

    for p in files:
        items, apis = scan_file(p, strict_vendor)
        rel = p.relative_to(dist).as_posix()
        # 词库/语料类产物（几万条中文），不是承诺，整文件跳过
        if len(items) > args.data_threshold:
            skipped_data.append((rel, len(items)))
            items = []
        for s in items:
            if s in seen:
                seen[s]["files"].add(rel)
                seen[s]["count"] += 1
                continue
            cat = classify(s)
            seen[s] = {"text": s, "cat": cat, "files": {rel}, "count": 1}
        for a in apis:
            api_hits.setdefault(a, set()).add(rel)

    label_skipped = 0
    for s, info in seen.items():
        info["files"] = sorted(info["files"])
        if info["cat"] in ("界面文案", "正文") and not args.include_labels:
            label_skipped += 1
            continue
        claims.append(info)

    order = {"自述缺口": 0, "能力承诺": 1, "状态文案": 2, "操作指引": 3, "界面文案": 4}
    claims.sort(key=lambda c: (order.get(c["cat"], 9), -c["count"], c["text"]))

    clm = []
    for i, c in enumerate(claims, 1):
        clm.append({
            "id": f"CLM-{i:04d}",
            "text": c["text"],
            "category": c["cat"],
            "severity": severity_of(c["cat"], c["text"]),
            "files": c["files"],
            "occurrences": c["count"],
            # 机器只能填到"待核验"，CLM-1/2 的最终判定必须有人或对账 AI 的证据
            "status": "待核验",
            "verdict": "",       # 空头 / 失效 / 错位 / 无证据 / 成立
            "evidence": "",      # 截图/响应/日志 + 哈希
            "owner": "",
        })

    # 接口差集：前端调用但后端未注册 → CLM-1 空头接口
    missing_api = []
    if args.routes:
        rp = Path(args.routes)
        if not rp.exists():
            print(f"SCAN FAILED: 路由清单不存在 {rp}")
            return 2
        routes = {ln.strip() for ln in rp.read_text(encoding="utf-8", errors="ignore").splitlines()
                  if ln.strip().startswith("/")}
        for api in sorted(api_hits):
            base = api.split("?")[0]
            if base not in routes:
                missing_api.append({"api": base, "files": sorted(api_hits[api]), "severity": "P0",
                                    "status": "待核验", "verdict": "空头接口"})

    outdir = Path(args.out)
    outdir.mkdir(parents=True, exist_ok=True)
    payload = {
        "scanned_at": datetime.now(timezone.utc).astimezone().isoformat(timespec="seconds"),
        "dist": dist.as_posix(),
        "files_scanned": len(files),
        "data_files_skipped": skipped_data,
        "label_strings_skipped": label_skipped,
        "claims_total": len(clm),
        "by_category": {k: sum(1 for c in clm if c["category"] == k) for k in order},
        "api_called": sorted(api_hits),
        "api_missing": missing_api,
        "claims": clm,
    }
    json_path = outdir / "claims.json"
    json_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")

    md = []
    md.append("# 承诺核验扫描报告（CLM）")
    md.append("")
    md.append(f"- 扫描时间：{payload['scanned_at']}")
    md.append(f"- 产物目录：`{dist.as_posix()}`")
    md.append(f"- 扫描文件：{len(files)} 个")
    md.append(f"- 承诺候选：**{len(clm)}** 条")
    md.append(f"- 分类：{{" + " / ".join(f"{k} {v}" for k, v in payload["by_category"].items()) + "}")
    md.append("")
    md.append("> 机器只能标到「待核验」。空头/失效的最终判定必须附证据（文案原文+位置+期望+实际+截图/响应+时间），")
    md.append("> 否则按标准 §9.3「证据缺失 → 该判定无效」处理，不得计入通过。")
    md.append("")

    if missing_api:
        md.append("## 一、空头接口（前端调用、后端无路由）")
        md.append("")
        md.append("| 接口 | 出现位置 | 级别 | 状态 |")
        md.append("|---|---|---|---|")
        for m in missing_api:
            md.append(f"| `{m['api']}` | {', '.join(m['files'][:3])} | {m['severity']} | 待核验 |")
        md.append("")

    md.append("## 二、自述缺口（开发自己写了「没做」，最高优先级）")
    md.append("")
    gap = [c for c in clm if c["category"] == "自述缺口"]
    if gap:
        md.append("| ID | 文案 | 出现位置 | 级别 |")
        md.append("|---|---|---|---|")
        for c in gap[: args.top]:
            md.append(f"| {c['id']} | {c['text'][:90]} | {', '.join(c['files'][:2])} | {c['severity']} |")
    else:
        md.append("_未发现自述缺口文案。注意：这可能意味着「没有缺失」，也可能意味着「缺失没有被写出来」——"
                  "必须靠基线清单（docs/完整性基线_*.csv）反向对账，不能只看这一节。_")
    md.append("")

    md.append("## 三、能力承诺（需逐条核验是否成立）")
    md.append("")
    cap = [c for c in clm if c["category"] == "能力承诺"]
    if cap:
        md.append("| ID | 文案 | 命中词 | 出现位置 | 级别 | 判定 |")
        md.append("|---|---|---|---|---|---|")
        for c in cap[: args.top]:
            verb = next((v for v in CLAIM_VERBS if v in c["text"]), "")
            md.append(f"| {c['id']} | {c['text'][:70]} | {verb} | {', '.join(c['files'][:2])} | {c['severity']} | 待核验 |")
    md.append("")

    md.append("## 四、后续动作")
    md.append("")
    md.append("1. `claims.json` 逐条回填 `verdict` / `evidence`（空头·失效·错位·无证据·成立）；")
    md.append("2. 自述缺口与空头接口按 P0 处理，未修复必须走「豁免 + 两人签字」；")
    md.append("3. 用 `docs/完整性基线_*.csv` 做反向对账（应有但没有的，本扫描抓不到）；")
    md.append("4. 结果登记工作簿 04 表（记录类型=承诺核验），跑门禁后才算闭环。")

    md_path = outdir / "claims.md"
    md_path.write_text("\n".join(md) + "\n", encoding="utf-8")

    print(f"SCAN OK: {len(files)} 文件 / {len(clm)} 条承诺候选 / 自述缺口 {len(gap)} 条 / 空头接口 {len(missing_api)} 条")
    print(f"  -> {json_path.as_posix()}")
    print(f"  -> {md_path.as_posix()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
