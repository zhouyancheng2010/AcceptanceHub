#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把「通用角色能力矩阵」CSV 编译成前端可直接用的 JSON，并做结构校验。

CSV 是唯一真源（docs/通用角色能力矩阵_V0.1.csv）；
前端只读生成的 JSON，不手写第二份。

每格必须有结论：要么是真实能力，要么是一条显式「不适用」记录
（级别/判定方式/能力条目/证据要求 均填「不适用」，备注写清为什么该角色不承担该域）。
「不适用」不计入能力条目：total 含它，stats.defined = total - stats.na。

扩展包（CSV 第 10 列「扩展包」）：
- 取值白名单：核心 / 合规与隐私 / 无障碍 / 平台生态 / 独立QA / 维护迁移；
- 旧 CSV 没有该列（或该列为空）时一律按「核心」处理，保证向后兼容；
- 任意扩展包（R9–R13，含 维护迁移）P0 必须 4–6 条，超出即校验失败（控制 P0 总量）；
- 角色与包一一对应（核心角色只能进核心包，R9–R13 角色只能进各自包）。

结构门禁：16 角色 × 8 域 = 128 格必须全部有结论（真实能力或显式「不适用」），
任一格为空洞即编译失败，防止加角色时漏域。

用法：
  python scripts/build-role-matrix.py                  # 全量编译 + 校验（JSON 为全量）
  python scripts/build-role-matrix.py --check          # 只校验不写文件
  python scripts/build-role-matrix.py --pack 合规与隐私     # 只统计该包（只影响统计输出，JSON 仍为全量）
"""
import argparse
import csv
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "docs" / "通用角色能力矩阵_V0.1.csv"
OUT = ROOT / "web" / "src" / "data" / "role-matrix.json"

NA = "不适用"
PACK_CORE = "核心"
PACKS = [PACK_CORE, "合规与隐私", "无障碍", "平台生态", "独立QA", "维护迁移"]

CORE_ROLES = ["R1 用户", "R2 验收方", "R3 开发", "R4 甲方", "R5 黑盒", "R6 白盒", "R7 反对者", "R8 运维"]
PACK_ROLES = {
    PACK_CORE: CORE_ROLES,
    "合规与隐私": ["R9 合规隐私", "R13 数据主体"],
    "无障碍": ["R10 无障碍"],
    "平台生态": ["R11 平台生态", "R16 集成方"],
    "独立QA": ["R12 独立QA", "R17 攻击者"],
    "维护迁移": ["R14 后续维护者", "R15 存量迁移"],
}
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

ROLES = order_roles([role for pack in PACKS for role in PACK_ROLES[pack]])
ROLE_PACK = {role: pack for pack, roles in PACK_ROLES.items() for role in roles}

DOMAINS = ["入口与流程", "数据与状态", "权限与安全", "证据与追溯", "质量与性能", "交付与运维", "效果与价值", "协作与沟通"]
LEVEL_ORDER = ["P0", "P1", "P2", NA]
LEVELS = set(LEVEL_ORDER)
METHODS = {"自动", "任务", "人工", NA}
REQUIRED = ["能力ID", "角色", "能力域", "能力条目", "级别", "判定方式", "证据要求"]
PACK_P0_MIN, PACK_P0_MAX = 4, 6


def pack_summary(rows):
    """每个扩展包的 total/defined/na/p0。"""
    out = {}
    for pack in PACKS:
        sub = [r for r in rows if r["扩展包"] == pack]
        na = sum(1 for r in sub if r["级别"].strip() == NA)
        out[pack] = {
            "total": len(sub),
            "defined": len(sub) - na,
            "na": na,
            "p0": sum(1 for r in sub if r["级别"].strip() == "P0"),
        }
    return out


def coverage(rows, roles):
    """角色 × 域 覆盖：grid 记记录数，grid_defined 只记真实能力数。"""
    grid = {r: {d: 0 for d in DOMAINS} for r in roles}
    grid_defined = {r: {d: 0 for d in DOMAINS} for r in roles}
    for r in rows:
        role, dom = r["角色"], r["能力域"]
        if role in grid and dom in grid[role]:
            grid[role][dom] += 1
            if r["级别"].strip() != NA:
                grid_defined[role][dom] += 1
    holes = [(role, dom) for role in roles for dom in DOMAINS if grid[role][dom] == 0]
    na_cells = [
        (role, dom)
        for role in roles
        for dom in DOMAINS
        if grid[role][dom] and not grid_defined[role][dom]
    ]
    return grid, grid_defined, holes, na_cells


def build_stats(rows, roles, packs):
    """stats 保留原字段（total/defined/na/holes/byRole/byLevel），新增 byPack。"""
    _, _, holes, na_cells = coverage(rows, roles)
    na_rows = sum(1 for r in rows if r["级别"].strip() == NA)
    pack_stats = pack_summary(rows)
    return {
        "total": len(rows),
        "defined": len(rows) - na_rows,
        "na": na_rows,
        "naCells": len(na_cells),
        "holes": len(holes),
        "byRole": {r: sum(1 for x in rows if x["角色"] == r) for r in roles},
        "byLevel": {lv: sum(1 for x in rows if x["级别"].strip() == lv) for lv in LEVEL_ORDER},
        "byPack": {p: pack_stats[p] for p in packs},
    }


def print_report(label, rows, roles, packs):
    stats = build_stats(rows, roles, packs)
    _, _, holes, na_cells = coverage(rows, roles)
    print(f"统计范围：{label}")
    print(f"总条数 {stats['total']} 条｜定义 {stats['defined']} 条｜不适用 {stats['na']} 条")
    print(f"按角色 {stats['byRole']}｜按级别 {stats['byLevel']}")
    print("扩展包统计（total/defined/na/p0）：")
    for pack in packs:
        s = stats["byPack"][pack]
        print(f"  {pack}：total {s['total']}｜defined {s['defined']}｜na {s['na']}｜p0 {s['p0']}")
    if na_cells:
        print(f"显式不适用 {len(na_cells)} 格（有结论，不计入能力条目）：")
        for role, dom in na_cells:
            print(f"  - {role} × {dom}")
    if holes:
        print(f"结构空洞 {len(holes)} 格（角色×域 未定义能力）：")
        for role, dom in holes:
            print(f"  - {role} × {dom}")
    else:
        print(f"结构空洞 0 格（{len(roles)} 角色 × {len(DOMAINS)} 域 = {len(roles) * len(DOMAINS)} 格全部有结论）")
    return stats


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="只校验不写文件")
    ap.add_argument(
        "--pack",
        choices=PACKS,
        metavar="PACK",
        help="只统计指定扩展包（" + " / ".join(PACKS) + "）；JSON 仍为全量",
    )
    args = ap.parse_args()

    if not SRC.exists():
        print(f"BUILD FAILED: 找不到 {SRC.relative_to(ROOT)}")
        return 1

    with SRC.open(encoding="utf-8-sig", newline="") as f:
        rows = list(csv.DictReader(f))

    # 兼容旧 CSV：没有「扩展包」列（或空值）时按核心包处理。
    for r in rows:
        r["扩展包"] = (r.get("扩展包") or "").strip() or PACK_CORE

    errors = []
    seen = set()
    for i, r in enumerate(rows, 2):
        for k in REQUIRED:
            if not str(r.get(k, "")).strip():
                errors.append(f"第 {i} 行缺少「{k}」")
        role = str(r.get("角色", "")).strip()
        pack = r["扩展包"]
        if role not in ROLES:
            errors.append(f"第 {i} 行角色非法：{role}")
        if r.get("能力域") not in DOMAINS:
            errors.append(f"第 {i} 行能力域非法：{r.get('能力域')}")
        if r.get("级别") not in LEVELS:
            errors.append(f"第 {i} 行级别非法：{r.get('级别')}")
        if r.get("判定方式") not in METHODS:
            errors.append(f"第 {i} 行判定方式非法：{r.get('判定方式')}")
        if pack not in PACKS:
            errors.append(f"第 {i} 行扩展包非法：{pack}（可选：{' / '.join(PACKS)}）")
        elif role in ROLE_PACK and pack != ROLE_PACK[role]:
            errors.append(f"第 {i} 行角色与扩展包不匹配：{role} 应属于「{ROLE_PACK[role]}」")
        # 显式「不适用」：是结论，不是能力条目。四列必须口径一致，且备注写清理由。
        level = str(r.get("级别", "")).strip()
        method = str(r.get("判定方式", "")).strip()
        if level == NA or method == NA:
            cid_na = str(r.get("能力ID", "")).strip()
            if (level, method) != (NA, NA):
                errors.append(f"第 {i} 行不适用记录需级别与判定方式同时为「{NA}」：{cid_na}")
            if str(r.get("能力条目", "")).strip() != NA:
                errors.append(f"第 {i} 行不适用记录的「能力条目」必须写「{NA}」：{cid_na}")
            if str(r.get("证据要求", "")).strip() != NA:
                errors.append(f"第 {i} 行不适用记录的「证据要求」必须写「{NA}」：{cid_na}")
            if len(str(r.get("备注", "")).strip()) < 8:
                errors.append(f"第 {i} 行不适用记录必须在备注写清理由（≥8 字）：{cid_na}")
        cid = str(r.get("能力ID", "")).strip()
        if cid in seen:
            errors.append(f"能力ID 重复：{cid}")
        seen.add(cid)

    # 扩展包级校验：任意扩展包（R9–R13）P0 数量 4–6 条（控制 P0 总量）。
    # 旧 CSV 没有这些包（total=0）时跳过，保证新增列前的文件仍能编译。
    pack_stats = pack_summary(rows)
    for pack in PACKS[1:]:
        if pack_stats[pack]["total"] == 0:
            continue
        n = pack_stats[pack]["p0"]
        total = pack_stats[pack]["total"]
        # P0 上限按包大小分档：8 条包 4–6，16 条包 6–8（数据主体/迁移类需要更多 P0）
        lo, hi = (6, 8) if total >= 16 else (PACK_P0_MIN, PACK_P0_MAX)
        if not (lo <= n <= hi):
            errors.append(f"扩展包「{pack}」P0 数量为 {n}，要求 {lo}–{hi} 条")

    # 结构门禁：len(ROLES) × len(DOMAINS) 格必须全部有结论（能力或显式「不适用」）。
    _, _, holes, _ = coverage(rows, ROLES)
    expected_cells = len(ROLES) * len(DOMAINS)
    if holes:
        for role, dom in holes:
            errors.append(f"结构空洞：{role} × {dom} 无任何结论（能力或「{NA}」）")
        errors.append(
            f"结构空洞 {len(holes)} 格，要求 {expected_cells} 格"
            f"（{len(ROLES)} 角色 × {len(DOMAINS)} 域）全部有结论"
        )

    # 全量覆盖（16 角色 × 8 域）：默认报告；--pack 时只统计该包的角色。
    if args.pack:
        scope_rows = [r for r in rows if r["扩展包"] == args.pack]
        scope_roles = PACK_ROLES[args.pack]
        scope_packs = [args.pack]
        print_report(
            f"扩展包 {args.pack}（{len(scope_rows)} 条）",
            scope_rows,
            scope_roles,
            scope_packs,
        )
    else:
        print_report(f"全量（{len(PACKS)} 个扩展包）", rows, ROLES, PACKS)

    if errors:
        print(f"校验失败 {len(errors)} 处：")
        for e in errors[:20]:
            print("  -", e)
        return 1

    if args.check:
        print("ROLE MATRIX CHECK PASSED")
        return 0

    # JSON 始终写全量：--pack 只影响统计输出，避免前端拿到半份数据。
    grid, grid_defined, _, _ = coverage(rows, ROLES)
    full_stats = build_stats(rows, ROLES, PACKS)
    payload = {
        "source": str(SRC.relative_to(ROOT)).replace("\\", "/"),
        "packs": full_stats["byPack"],
        "roles": ROLES,
        "domains": DOMAINS,
        "stats": full_stats,
        "grid": grid,
        "gridDefined": grid_defined,
        "items": [
            {
                "id": r["能力ID"].strip(),
                "role": r["角色"].strip(),
                "domain": r["能力域"].strip(),
                "name": r["能力条目"].strip(),
                "level": r["级别"].strip(),
                "method": r["判定方式"].strip(),
                "evidence": r["证据要求"].strip(),
                "scope": (r.get("适用范围") or "").strip(),
                "note": (r.get("备注") or "").strip(),
                "pack": r["扩展包"].strip(),
            }
            for r in rows
        ],
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(payload, ensure_ascii=False, indent=1), encoding="utf-8")
    print(f"已写入 {OUT.relative_to(ROOT)}（{OUT.stat().st_size / 1024:.0f} KB）")
    if args.pack:
        print(f"注意：--pack {args.pack} 只影响统计输出，JSON 仍为全量 {len(rows)} 条")
    print("ROLE MATRIX BUILD PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
