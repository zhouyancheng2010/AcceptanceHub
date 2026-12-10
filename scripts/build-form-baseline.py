#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把「形态基线」CSV 编译成前端可直接用的 JSON，并做结构与内容校验。

形态基线回答的是「这种产品形态天生该有什么」：
  - 能力矩阵 docs/通用角色能力矩阵_V0.1.csv     -> 每角色 8 条能力（判定方式/证据）
  - 任务矩阵 docs/通用角色任务矩阵_V0.1.csv     -> 每角色 4 条标准用户任务（判据/证据）
  - 形态基线 docs/形态基线_V0.1.csv             -> 每种产品形态的形态惯例（判据/证据）
能力/任务按「风险/职责」组织，形态基线按「产品交付形态」组织，四维互补。

CSV 是唯一真源；本脚本只做「校验 + 编译」，不反向生成 CSV。
校验项：
  1. 固定表头与固定列，CSV 保留 UTF-8 BOM（否则 Excel 打开中文乱码）；
  2. 形态、级别、默认值白名单；
  3. 基线ID 唯一、前缀与形态匹配（WIN/WEB/CLI/API/MOB，移动App 另有冻结的 APP-B01..B12），
     且同一形态内编号从 B01 连续无空洞（新增项必须续号，不允许跳号）；
  4. 基线项、为什么必须有、判据、证据要求均非空；
  5. 每种形态的「必备」条数下限（Windows桌面>=40、Web后台>=22、CLI>=12、
     服务端API>=16、移动App>=12）；
  6. 必备项默认必须勾选为「是」；
  7. 每种形态的「必备」占比不超过 75%（留出裁量空间，见
     docs/形态基线_30案例反查_V0.1.md 第四节）；
  8. 性能容量 必须档位化：每条判据都要写明 S 档（NAS 单机）实测阈值，
     或更高档位（M/L/XL）的要求，不允许只写一套阈值；
  9. 性能容量的「架构就绪」条目（判据以「架构就绪」开头）只证明已预留，
     不要求当前档位达标，级别固定 推荐、默认 否，且判据必须写明「已预留」。

用法：
  python scripts/build-form-baseline.py            # 校验 + 编译
  python scripts/build-form-baseline.py --check    # 只校验不写文件
"""
import argparse
import csv
import json
import re
import sys
from pathlib import Path

# 被 CI/工具重定向时按 UTF-8 输出，避免中文形态名在日志里变成乱码；
# 交互式终端仍交给 Python 的 Windows 控制台编码处理。
if not sys.stdout.isatty() and hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "docs" / "形态基线_V0.1.csv"
OUT = ROOT / "web" / "src" / "data" / "form-baseline.json"

FORMS = ["Windows桌面", "Web后台", "CLI工具", "服务端API", "移动App", "服务端部署", "性能容量"]
LEVELS = ("必备", "推荐", "可选")
DEFAULTS = ("是", "否")
COLUMNS = ["形态", "基线ID", "基线项", "为什么必须有", "判据", "证据要求", "级别", "默认"]
ID_PREFIX = {
    "Windows桌面": "WIN",
    "Web后台": "WEB",
    "CLI工具": "CLI",
    "服务端API": "API",
    "移动App": "MOB",
    "服务端部署": "DEP",
    "性能容量": "PERF",
}
# 移动App 的 APP-B01..B12 已随前端已存数据固化（web/src/stores/workspace.js 按 id 保存
# 勾选结果），改名会让老项目丢失勾选；因此 APP 作为冻结的历史前缀保留，新增项只用 MOB。
LEGACY_PREFIX = {"移动App": {"APP": (1, 12)}}
MAIN_PREFIX_MIN = {"移动App": 13}
MIN_REQUIRED = {
    "Windows桌面": 40,
    "Web后台": 22,
    "CLI工具": 12,
    "服务端API": 16,
    "移动App": 12,
    "服务端部署": 18,
    "性能容量": 18,
}
# 必备项占比上限：留出裁量空间，避免「全选必备」等于「全部都要做」。
RATIO_MAX = 0.75
# 性能容量档位化：判据必须回答「S 档（NAS 单机）实测是否达标」，
# 只写一套阈值就分不清「现在不达标」还是「架构没准备好」。
TIER_FORM = "性能容量"
TIER_KEYWORDS = ("S档", "档位")
# 架构就绪项用判据前缀标记：只证明「已预留」，不要求当前档位达标，
# 因而固定 推荐 / 默认否，避免挤占必备项与当前交付节奏。
READINESS_MARK = "架构就绪"
READINESS_LEVEL = "推荐"
READINESS_DEFAULT = "否"
READINESS_PROOF = "已预留"
REQUIRED_TEXT = ["基线项", "为什么必须有", "判据", "证据要求"]
ID_RE = re.compile(r"^(WIN|WEB|CLI|API|APP|MOB|DEP|PERF)-B(\d{2})$")
BOM = b"\xef\xbb\xbf"


def load_rows():
    """读取 CSV，返回 (表头, 原始行) 或抛异常。"""
    with SRC.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        header = [h.strip() for h in (reader.fieldnames or [])]
        rows = list(reader)
    return header, rows


def main() -> int:
    ap = argparse.ArgumentParser(description="校验并编译形态基线")
    ap.add_argument("--check", action="store_true", help="只校验，不写 JSON")
    args = ap.parse_args()

    if not SRC.exists():
        print(f"BUILD FAILED: 找不到 {SRC.relative_to(ROOT).as_posix()}")
        return 1

    try:
        header, raw_rows = load_rows()
    except Exception as exc:  # noqa: BLE001 - 统一转成校验错误
        print(f"BUILD FAILED: CSV 读取失败：{exc}")
        return 1

    errors = []
    # CSV 是唯一真源；缺 BOM 会让 Excel 把中文形态名显示成乱码，也让部分导入工具误判编码。
    if not SRC.read_bytes().startswith(BOM):
        errors.append("CSV 缺少 UTF-8 BOM：Excel 打开中文会乱码，请以 utf-8-sig 保存")
    if header != COLUMNS:
        missing = [c for c in COLUMNS if c not in header]
        extra = [c for c in header if c not in COLUMNS]
        print(f"BUILD FAILED: 表头必须是 {','.join(COLUMNS)}"
              f"（缺少 {missing}；多出 {extra}）")
        return 1

    items = []
    seen = {}
    numbers = {}
    for line_no, raw in enumerate(raw_rows, 2):
        # 完全空白行跳过；其余行一律按有效记录校验，避免“空行混过”
        row = {k: (v or "").strip() for k, v in raw.items() if k is not None}
        if not any(row.values()):
            continue
        if None in raw:
            errors.append(f"第 {line_no} 行存在多余列（表头只有 {len(COLUMNS)} 列）")

        for key in COLUMNS:
            if not row.get(key):
                errors.append(f"第 {line_no} 行缺少「{key}」")

        form = row.get("形态", "")
        if form not in FORMS:
            errors.append(f"第 {line_no} 行形态非法：{form}（允许 {'/'.join(FORMS)}）")

        level = row.get("级别", "")
        if level not in LEVELS:
            errors.append(f"第 {line_no} 行级别非法：{level}（允许 {'/'.join(LEVELS)}）")

        default_raw = row.get("默认", "")
        if default_raw not in DEFAULTS:
            errors.append(f"第 {line_no} 行默认值非法：{default_raw}（允许 是/否）")
        elif level == "必备" and default_raw != "是":
            errors.append(f"第 {line_no} 行必备项默认必须为「是」")

        baseline_id = row.get("基线ID", "")
        m = ID_RE.match(baseline_id)
        if not m:
            errors.append(f"第 {line_no} 行基线ID 格式非法"
                          f"（应为 WIN/WEB/CLI/API/MOB/DEP-Bnn）：{baseline_id}")
        else:
            prefix, number = m.group(1), int(m.group(2))
            if form in ID_PREFIX:
                if prefix == ID_PREFIX[form]:
                    min_no = MAIN_PREFIX_MIN.get(form, 1)
                    if number < min_no:
                        errors.append(
                            f"第 {line_no} 行基线ID {baseline_id} 落在冻结号段："
                            f"形态「{form}」的 {prefix} 前缀从 B{min_no:02d} 起编"
                            f"（B01–B{min_no - 1:02d} 为不可变的历史 ID）")
                elif prefix in LEGACY_PREFIX.get(form, {}):
                    lo, hi = LEGACY_PREFIX[form][prefix]
                    if not lo <= number <= hi:
                        errors.append(
                            f"第 {line_no} 行基线ID {baseline_id} 超出冻结号段："
                            f"形态「{form}」的 {prefix} 前缀只允许 B{lo:02d}–B{hi:02d}，"
                            f"新增项请用 {ID_PREFIX[form]} 续号")
                else:
                    errors.append(
                        f"第 {line_no} 行基线ID {baseline_id} 与形态「{form}」不匹配"
                        f"（该形态前缀应为 {ID_PREFIX[form]}）")
                numbers.setdefault(form, []).append(number)
        if baseline_id in seen:
            errors.append(f"基线ID 重复：{baseline_id}（第 {seen[baseline_id]} 行与第 {line_no} 行）")
        else:
            seen[baseline_id] = line_no

        for key in REQUIRED_TEXT:
            if not row.get(key):
                errors.append(f"第 {line_no} 行「{key}」为空（必须可判定、可取证）")

        # 性能容量必须档位化：判据要落到「S 档实测」或更高档位要求，
        # 否则 NAS 单机与 M/L/XL 档共用一套阈值，验收时无法分档。
        if form == TIER_FORM:
            judge = row.get("判据", "")
            if not any(k in judge for k in TIER_KEYWORDS):
                errors.append(
                    f"第 {line_no} 行「{TIER_FORM}」判据未档位化："
                    f"必须写明 S档（NAS 单机实测）阈值或更高档位要求"
                    f"（判据需含「S档」或「档位」），当前：{judge[:40]}")
            if judge.startswith(READINESS_MARK):
                if READINESS_PROOF not in judge:
                    errors.append(
                        f"第 {line_no} 行就绪度条目判据未写明「{READINESS_PROOF}」："
                        f"就绪度只证明架构预留，不要求当前档位达标")
                if level != READINESS_LEVEL:
                    errors.append(
                        f"第 {line_no} 行就绪度条目级别必须为「{READINESS_LEVEL}」"
                        f"（就绪度不是当前交付的必做项）")
                if default_raw != READINESS_DEFAULT:
                    errors.append(
                        f"第 {line_no} 行就绪度条目默认必须为「{READINESS_DEFAULT}」")

        items.append({
            "form": form,
            "id": baseline_id,
            "name": row.get("基线项", ""),
            "why": row.get("为什么必须有", ""),
            "judge": row.get("判据", ""),
            "evidence": row.get("证据要求", ""),
            "level": level,
            "default": default_raw == "是",
        })

    stats = {}
    tier_stats = {}
    by_level = {form: {lv: 0 for lv in LEVELS} for form in FORMS}
    for form in FORMS:
        rows_of_form = [x for x in items if x["form"] == form]
        total = len(rows_of_form)
        required = sum(1 for x in rows_of_form if x["level"] == "必备")
        stats[form] = {"total": total, "required": required}
        # 档位化 = 按 S 档实测阈值验收的条目；
        # 就绪度 = 判据以「架构就绪」开头、只证明已预留的条目。
        readiness = sum(
            1 for x in rows_of_form
            if x["form"] == TIER_FORM and x["judge"].startswith(READINESS_MARK))
        tier_stats[form] = {"tiered": total - readiness, "readiness": readiness}
        for x in rows_of_form:
            if x["level"] in by_level[form]:
                by_level[form][x["level"]] += 1
        if total == 0:
            errors.append(f"形态「{form}」没有任何基线项")
            continue
        if required < MIN_REQUIRED[form]:
            errors.append(f"形态「{form}」必备 {required} 条，低于下限 {MIN_REQUIRED[form]} 条")
        if required / total > RATIO_MAX:
            errors.append(
                f"形态「{form}」必备占比 {required}/{total} = {required / total:.1%}，"
                f"超过上限 {RATIO_MAX:.0%}（必备项过多等于没有裁量空间）")
        # 新增项必须续号：同一形态的编号从 B01 连续到 Bn，不允许跳号或重号。
        nums = sorted(numbers.get(form, []))
        expected = list(range(1, len(nums) + 1))
        if nums != expected:
            missing = [f"B{n:02d}" for n in expected if n not in nums]
            jump = [f"B{n:02d}" for n in nums if n > len(nums)]
            dup = sorted({n for n in nums if nums.count(n) > 1})
            detail = []
            if jump:
                detail.append(f"跳号或越界 {jump}")
            elif missing:
                detail.append(f"缺号 {missing}")
            if dup:
                detail.append(f"重号 {[f'B{n:02d}' for n in dup]}")
            if not detail:
                detail.append(f"实际编号 {[f'B{n:02d}' for n in nums]}")
            errors.append(f"形态「{form}」基线ID 未从 B01 连续编号：{'；'.join(detail)}")

    for form in FORMS:
        detail = " / ".join(f"{lv} {by_level[form][lv]}" for lv in LEVELS)
        total = stats[form]["total"]
        ratio = stats[form]["required"] / total if total else 0.0
        if form == TIER_FORM:
            tiered = tier_stats[form]["tiered"]
            readiness = tier_stats[form]["readiness"]
            print(f"{form}: 共 {total} 条，必备 {stats[form]['required']}"
                  f"（{ratio:.1%}），就绪度 {readiness}")
            print(f"  档位化 {tiered} 条 / 就绪度 {readiness} 条"
                  f"（档位化=按 S档 实测阈值验收；就绪度=只证明已预留，"
                  f"{READINESS_LEVEL}且默认{READINESS_DEFAULT}）")
            continue
        print(f"{form}: 共 {total} 条，必备 {stats[form]['required']} 条"
              f"（占 {ratio:.1%}，上限 {RATIO_MAX:.0%}；{detail}）")
    print(f"合计 {len(items)} 条")

    if errors:
        print(f"校验失败 {len(errors)} 处：")
        for e in errors[:20]:
            print("  -", e)
        if len(errors) > 20:
            print(f"  ... 其余 {len(errors) - 20} 处省略")
        print("FORM BASELINE BUILD FAILED")
        return 1

    if args.check:
        print("FORM BASELINE CHECK PASSED")
        return 0

    payload = {
        "source": SRC.relative_to(ROOT).as_posix(),
        "forms": FORMS,
        "stats": stats,
        "items": items,
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(payload, ensure_ascii=False, indent=1) + "\n",
                   encoding="utf-8")
    print(f"已写入 {OUT.relative_to(ROOT).as_posix()}"
          f"（{OUT.stat().st_size / 1024:.0f} KB）")
    print("FORM BASELINE BUILD PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
