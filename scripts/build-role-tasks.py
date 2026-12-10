#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把「通用角色任务矩阵」CSV 编译成前端可直接用的 JSON，并做结构与内容校验。

任务矩阵回答的是「能不能做成」，与能力矩阵的「有没有」互补：
  - 能力矩阵 docs/通用角色能力矩阵_V0.1.csv  ->  每角色 8 条能力（判定方式/证据要求）
  - 任务矩阵 docs/通用角色任务矩阵_V0.1.csv  ->  每角色 4 条标准用户任务（判据/证据）

CSV 是唯一真源；本脚本只做「校验 + 编译」，不反向生成 CSV。
关联能力ID 会与能力矩阵交叉校验（必须存在、且属于同一角色），防止瞎填。

任务按「扩展包」分组：核心 / 合规与隐私 / 无障碍 / 平台生态 / 独立QA / 维护迁移。
「扩展包」列缺省或留空按 核心 处理（兼容无该列的旧表）；JSON 输出 packs 汇总与
tasks[].pack，stats 增加 byPack。角色白名单 16 个（R1–R12 沿用 + V13–V16 视角），
每角色必须恰好 4 条；关联能力ID 只允许引用实际存在的同角色能力（不存在即报错）。

用法：
  python scripts/build-role-tasks.py            # 校验 + 编译
  python scripts/build-role-tasks.py --check    # 只校验不写文件
"""
import argparse
import csv
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "docs" / "通用角色任务矩阵_V0.1.csv"
CAP_SRC = ROOT / "docs" / "通用角色能力矩阵_V0.1.csv"
OUT = ROOT / "web" / "src" / "data" / "role-tasks.json"

# 角色/视角的显示顺序：核心 R1–R8，然后按包分组（合规 → 无障碍 → 平台 → 独立QA → 维护迁移）
ROLE_ORDER = [
    "R1 用户", "R2 验收方", "R3 开发", "R4 甲方", "R5 黑盒", "R6 白盒", "R7 反对者", "R8 运维",
    "R9 合规隐私", "R13 数据主体",
    "R10 无障碍",
    "R11 平台生态", "R16 集成方",
    "R12 独立QA", "R17 攻击者",
    "R14 后续维护者", "R15 存量迁移",
]


def order_roles(names):
    """按 ROLE_ORDER 排序；未列出的角色排在最后（按名称）。"""
    idx = {n: i for i, n in enumerate(ROLE_ORDER)}
    return sorted(names, key=lambda n: (idx.get(n, 10_000), n))

ROLES = order_roles(["R1 用户", "R2 验收方", "R3 开发", "R4 甲方",
         "R5 黑盒", "R6 白盒", "R7 反对者", "R8 运维",
         "R9 合规隐私", "R10 无障碍", "R11 平台生态", "R12 独立QA",
         "R13 数据主体", "R14 后续维护者", "R15 存量迁移", "R16 集成方", "R17 攻击者"])
ROLE_CODES = {role: role.split(" ", 1)[0] for role in ROLES}
LEVELS = {"P0", "P1", "P2"}
PACKS = ["核心", "合规与隐私", "无障碍", "平台生态", "独立QA", "维护迁移"]
DEFAULT_PACK = "核心"
COLUMNS = ["任务ID", "角色", "任务名称", "前置条件", "判据", "证据要求", "级别",
           "关联能力ID", "扩展包"]
BASE_COLUMNS = COLUMNS[:-1]       # 兼容旧表：无「扩展包」列时全部按 核心 处理
REQUIRED = COLUMNS[:7]            # 关联能力ID/扩展包 允许留空（未关联 / 缺省核心）
TASKS_PER_ROLE = 4
TASK_ID_RE = re.compile(r"^T-(R\d{1,2})-(\d{2})$")
CAP_ID_RE = re.compile(r"^R\d{1,2}-C\d{2}$")


def load_cap_ids():
    """读取能力矩阵，返回 ({角色: {能力ID}}, 错误信息)。

    能力矩阵是关联能力ID 的判定依据，缺失即视为不可判定（fail-closed），
    避免「删掉能力矩阵就能绕过校验」。
    """
    if not CAP_SRC.exists():
        return None, f"找不到 {CAP_SRC.relative_to(ROOT).as_posix()}，无法校验关联能力ID"
    try:
        with CAP_SRC.open(encoding="utf-8-sig", newline="") as f:
            rows = list(csv.DictReader(f))
    except Exception as exc:  # noqa: BLE001 - 统一转成校验错误
        return None, f"能力矩阵读取失败：{exc}"
    if not rows or "能力ID" not in rows[0] or "角色" not in rows[0]:
        return None, "能力矩阵缺少「能力ID/角色」列，无法校验关联能力ID"
    caps = {r: set() for r in ROLES}
    for r in rows:
        role = (r.get("角色") or "").strip()
        cid = (r.get("能力ID") or "").strip()
        if role in caps and cid:
            caps[role].add(cid)
    return caps, None


def parse_caps(raw, role, line_no, cap_ids, errors):
    """拆分并校验 关联能力ID（| 分隔）；返回保序去重后的列表。"""
    items = [x.strip() for x in (raw or "").split("|") if x.strip()]
    out = []
    for cid in items:
        if not CAP_ID_RE.match(cid):
            errors.append(f"第 {line_no} 行关联能力ID 格式非法：{cid}")
            continue
        if cid.split("-", 1)[0] != ROLE_CODES.get(role):
            errors.append(f"第 {line_no} 行关联能力ID {cid} 不属于角色「{role}」")
            continue
        if cap_ids is not None and cid not in cap_ids.get(role, set()):
            errors.append(f"第 {line_no} 行关联能力ID {cid} 在能力矩阵中不存在")
            continue
        if cid in out:
            errors.append(f"第 {line_no} 行关联能力ID 重复：{cid}")
            continue
        out.append(cid)
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="校验并编译通用角色任务矩阵")
    ap.add_argument("--check", action="store_true", help="只校验，不写 JSON")
    args = ap.parse_args()

    if not SRC.exists():
        print(f"BUILD FAILED: 找不到 {SRC.relative_to(ROOT)}")
        return 1

    with SRC.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        header = [h.strip() for h in (reader.fieldnames or [])]
        raw_rows = list(reader)

    errors = []
    if header not in (COLUMNS, BASE_COLUMNS):
        missing = [c for c in BASE_COLUMNS if c not in header]
        extra = [c for c in header if c not in COLUMNS]
        errors.append(f"表头与固定列不一致；缺少 {missing}；多出 {extra}")
        print(f"BUILD FAILED: 表头必须是 {','.join(COLUMNS)}"
              "（兼容不含「扩展包」列的旧表，缺省核心）")
        return 1

    cap_ids, cap_err = load_cap_ids()
    if cap_err:
        errors.append(cap_err)

    tasks = []
    seen = {}
    for i, r in enumerate(raw_rows, 2):
        r = {k: (v or "").strip() for k, v in r.items() if k is not None}
        if not any(r.values()):
            continue

        for k in REQUIRED:
            if not r.get(k):
                errors.append(f"第 {i} 行缺少「{k}」")

        role = r.get("角色", "")
        if role not in ROLES:
            errors.append(f"第 {i} 行角色非法：{role}")

        # 扩展包：列缺失/留空都按 核心；非白名单取值直接报错
        pack = (r.get("扩展包") or "").strip() or DEFAULT_PACK
        if pack not in PACKS:
            errors.append(f"第 {i} 行扩展包非法：{pack}（允许 {'/'.join(PACKS)}）")

        level = r.get("级别", "")
        if level not in LEVELS:
            errors.append(f"第 {i} 行级别非法：{level}")

        tid = r.get("任务ID", "")
        m = TASK_ID_RE.match(tid)
        if not m:
            errors.append(f"第 {i} 行任务ID 格式非法"
                          f"（应为 T-Rx-NN，x=1..16）：{tid}")
        elif role in ROLES and m.group(1) != ROLE_CODES[role]:
            errors.append(f"第 {i} 行任务ID {tid} 与角色「{role}」不匹配")
        if tid in seen:
            errors.append(f"任务ID 重复：{tid}（第 {seen[tid]} 行与第 {i} 行）")
        else:
            seen[tid] = i

        judge = r.get("判据", "")
        if not judge:
            errors.append(f"第 {i} 行判据为空（判据必须可判定：能截图/能断言）")

        caps = parse_caps(r.get("关联能力ID", ""), role, i, cap_ids, errors)
        tasks.append({
            "id": tid,
            "role": role,
            "name": r.get("任务名称", ""),
            "pre": r.get("前置条件", ""),
            "judge": judge,
            "evidence": r.get("证据要求", ""),
            "level": level,
            "caps": caps,
            "pack": pack,
        })

    by_role = {role: sum(1 for t in tasks if t["role"] == role) for role in ROLES}
    by_level = {lv: sum(1 for t in tasks if t["level"] == lv) for lv in sorted(LEVELS)}
    by_pack = {p: sum(1 for t in tasks if t["pack"] == p) for p in PACKS}
    wrong = [role for role in ROLES if by_role[role] != TASKS_PER_ROLE]
    for role in wrong:
        errors.append(f"角色「{role}」有 {by_role[role]} 条任务"
                      f"（要求每角色恰好 {TASKS_PER_ROLE} 条）")

    cap_refs = sorted({c for t in tasks for c in t["caps"]})
    unlinked = [t["id"] for t in tasks if not t["caps"]]
    stats = {
        "total": len(tasks),
        "byRole": by_role,
        "byLevel": by_level,
        "byPack": by_pack,
        "capRefs": len(cap_refs),
        "unlinked": len(unlinked),
    }
    packs = {p: {"total": by_pack[p]} for p in PACKS}

    print(f"任务条目 {stats['total']} 条｜按角色 "
          + " ".join(f"{k}={v}" for k, v in by_role.items()))
    print("按级别 " + " ".join(f"{k}={v}" for k, v in by_level.items()))
    print("按扩展包 " + "｜".join(f"{p}={by_pack[p]}" for p in PACKS))
    print(f"关联能力 {stats['capRefs']} 个（未关联 {stats['unlinked']} 条"
          + (f"：{', '.join(unlinked)}" if unlinked else "") + "）")

    if errors:
        print(f"校验失败 {len(errors)} 处：")
        for e in errors[:20]:
            print("  -", e)
        if len(errors) > 20:
            print(f"  ... 其余 {len(errors) - 20} 处省略")
        return 1

    if args.check:
        print("ROLE TASKS CHECK PASSED")
        return 0

    payload = {
        "source": SRC.relative_to(ROOT).as_posix(),
        "roles": ROLES,
        "packs": packs,
        "stats": stats,
        "tasks": tasks,
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(payload, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"已写入 {OUT.relative_to(ROOT).as_posix()}（{OUT.stat().st_size / 1024:.0f} KB）")
    print("ROLE TASKS BUILD PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
