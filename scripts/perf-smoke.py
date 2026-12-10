#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""AcceptanceHub 数据层单机压测（自包含，仅用 Python 标准库）。

只压 **SQLite 数据层**，不压 Web/HTTP 层：
    主键点查 / 复合索引范围查 / 游标分页(keyset) vs 深 offset / 批量写入。

对齐 ``docs/形态基线_V0.1.csv``：
    PERF-B13 单表 100 万行带索引查询 P95 ≤ 300ms
    PERF-B14 分页用 keyset，禁止深 offset；深页与首页差异 ≤ 2 倍
    PERF-B16 批量写入 ≥ 1000 行/秒（单机）
    PERF-B19 标称并发下 P95 ≤ 1s、错误率 < 1%（数据层部分）

用法
----
    python scripts/perf-smoke.py --db artifacts/perf/perf.db --duration 10
    python scripts/perf-smoke.py --db artifacts/perf/perf.db --concurrency 10 --duration 30
    python scripts/perf-smoke.py --queries read  --duration 30
    python scripts/perf-smoke.py --queries write --duration 30
    python scripts/perf-smoke.py --queries mixed --duration 30 --json artifacts/perf/smoke.json

注意
----
* 压测会往库里建一张 ``perf_write_probe`` 临时表，结束后清空，不影响业务表。
* ``--queries read`` 的连接带 ``PRAGMA query_only=ON``，保证不写业务数据。
* 本机若被其它进程占满 CPU，P95 会明显偏高；结论里请一并记录机器负载。
"""

from __future__ import annotations

import argparse
import json
import math
import os
import platform
import random
import sqlite3
import sys
import time
import unicodedata
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timedelta, timezone
from pathlib import Path

# --------------------------------------------------------------------------- 常量
ROOT = Path(__file__).resolve().parents[1]
DEFAULT_DB = ROOT / "artifacts" / "perf" / "perf.db"

WRITE_BATCH = 1000              # 批量写入：1000 行/批
RESERVOIR = 20000               # 每线程每类最多保留的延迟样本（蓄水池抽样）
TABLES = ("project", "candidate", "evidence", "fact", "finding", "audit_event")

TARGET_POINT_P95_MS = 10.0      # 主键点查 P95
TARGET_RANGE_P95_MS = 100.0     # 复合索引范围查 P95
TARGET_DEEP_PAGE_RATIO = 2.0    # keyset 深页 / 首页
TARGET_ROWS_PER_SEC = 1000.0    # 批量写入
TARGET_OVERALL_P95_MS = 1000.0  # PERF-B19
TARGET_ERROR_RATE = 0.01        # PERF-B19

READ_SCHEDULE = ["point"] * 5 + ["range_finding"] * 3 + ["range_audit"] * 2
MIXED_SCHEDULE = ["point"] * 4 + ["range_finding"] * 2 + ["range_audit"] * 1 + ["write"] * 3

LABELS = {
    "point": "主键点查 fact.id",
    "range_finding": "范围查 项目+时间(finding)",
    "range_audit": "范围查 动作+时间(audit)",
    "write": "批量写入 1000行/批",
}

POINT_SQL = "SELECT id, candidate_id, subject, confidence FROM fact WHERE id = ?"
RANGE_FINDING_SQL = (
    "SELECT id, sev, stage, created_at FROM finding "
    "WHERE project_id = ? AND created_at BETWEEN ? AND ? "
    "ORDER BY created_at DESC LIMIT 100"
)
RANGE_AUDIT_SQL = (
    "SELECT seq, at, actor, role, action FROM audit_event "
    "WHERE action = ? AND at BETWEEN ? AND ? "
    "ORDER BY at DESC LIMIT 100"
)
PROBE_SQL = "SELECT id, candidate_id, subject, server_at FROM fact"
INSERT_PROBE = "INSERT INTO perf_write_probe(payload, at, worker) VALUES (?,?,?)"
CREATE_PROBE = (
    "CREATE TABLE IF NOT EXISTS perf_write_probe("
    "id INTEGER PRIMARY KEY AUTOINCREMENT, payload TEXT NOT NULL, "
    "at TEXT NOT NULL, worker INTEGER NOT NULL)"
)


# --------------------------------------------------------------------------- 工具
def force_utf8() -> None:
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass


def disp(path: Path) -> str:
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except Exception:
        return str(path)


def human_int(n: float) -> str:
    return f"{int(n):,}"


def human_bytes(n: int) -> str:
    units = ("B", "KB", "MB", "GB")
    v = float(n)
    for u in units:
        if v < 1024 or u == units[-1]:
            return f"{v:.1f} {u}"
        v /= 1024
    return f"{v:.1f} GB"


def db_bytes(db_path: Path) -> int:
    total = 0
    for suffix in ("", "-wal", "-shm"):
        p = Path(str(db_path) + suffix)
        if p.exists():
            total += p.stat().st_size
    return total


def pct(sorted_vals: list[float], q: float) -> float:
    """线性插值分位数；空样本返回 nan。"""
    n = len(sorted_vals)
    if n == 0:
        return float("nan")
    if n == 1:
        return sorted_vals[0]
    pos = (n - 1) * q / 100.0
    lo = int(math.floor(pos))
    hi = int(math.ceil(pos))
    if lo == hi:
        return sorted_vals[lo]
    return sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * (pos - lo)


def dwidth(text: str) -> int:
    return sum(2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1 for ch in text)


def pad(text: str, width: int, right: bool = False) -> str:
    gap = max(0, width - dwidth(text))
    return (" " * gap + text) if right else (text + " " * gap)


def print_table(headers: list[str], rows: list[list[str]], right_from: int = 1) -> None:
    widths = [dwidth(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            widths[i] = max(widths[i], dwidth(cell))
    print("  " + "  ".join(
        pad(h, widths[i], i >= right_from) for i, h in enumerate(headers)))
    print("  " + "  ".join("-" * w for w in widths))
    for row in rows:
        print("  " + "  ".join(
            pad(c, widths[i], i >= right_from) for i, c in enumerate(row)))


# --------------------------------------------------------------------------- 上下文
class Ctx:
    def __init__(self, db: str, page_size: int, deep_page: int):
        self.db = db
        self.page_size = page_size
        self.deep_page = deep_page
        self.point_min = 1
        self.point_max = 1
        self.projects: list[str] = []
        self.bounds: dict[str, tuple[str, str]] = {}
        self.audit_windows: list[tuple[str, str, str]] = []
        self.now_iso = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def open_conn(db: str, write: bool = False) -> sqlite3.Connection:
    con = sqlite3.connect(db, timeout=30.0, isolation_level=None)
    con.execute("PRAGMA busy_timeout=15000")
    con.execute("PRAGMA synchronous=NORMAL")
    con.execute("PRAGMA temp_store=MEMORY")
    con.execute("PRAGMA cache_size=-8192")       # 8 MB/连接，避免多线程把内存打满
    con.execute("PRAGMA mmap_size=67108864")     # 64 MB
    if not write:
        con.execute("PRAGMA query_only=ON")
    return con


# --------------------------------------------------------------------------- 操作
def op_point(con, wid, seq, rng, ctx):
    rid = rng.randint(ctx.point_min, ctx.point_max)
    row = con.execute(POINT_SQL, (rid,)).fetchone()
    return (1 if row else 0), bool(row)


def op_range_finding(con, wid, seq, rng, ctx):
    p = ctx.projects[rng.randrange(len(ctx.projects))]
    lo, hi = ctx.bounds[p]
    rows = con.execute(RANGE_FINDING_SQL, (p, lo, hi)).fetchall()
    return len(rows), bool(rows)


def op_range_audit(con, wid, seq, rng, ctx):
    action, lo, hi = ctx.audit_windows[rng.randrange(len(ctx.audit_windows))]
    rows = con.execute(RANGE_AUDIT_SQL, (action, lo, hi)).fetchall()
    return len(rows), bool(rows)


def op_write(con, wid, seq, rng, ctx):
    rows = [(f"w{wid}-{seq}-{j}", ctx.now_iso, wid) for j in range(WRITE_BATCH)]
    for attempt in range(6):
        try:
            con.execute("BEGIN IMMEDIATE")
            con.executemany(INSERT_PROBE, rows)
            con.commit()
            return WRITE_BATCH, None
        except sqlite3.OperationalError as exc:
            try:
                con.rollback()
            except sqlite3.Error:
                pass
            msg = str(exc).lower()
            if ("locked" in msg or "busy" in msg) and attempt < 5:
                time.sleep(0.05 * (attempt + 1))
                continue
            raise
    raise sqlite3.OperationalError("write retry exhausted")


OPS = {
    "point": op_point,
    "range_finding": op_range_finding,
    "range_audit": op_range_audit,
    "write": op_write,
}


# --------------------------------------------------------------------------- 并发
def worker(wid: int, ctx: Ctx, schedule: list[str], deadline: float, seed: int):
    con = open_conn(ctx.db, write=("write" in schedule))
    rng = random.Random(seed * 997 + wid)
    local: dict[str, dict] = {}
    err_by: dict[str, int] = {}
    err_sample: list[str] = []
    seq = 0
    try:
        while time.perf_counter() < deadline:
            name = schedule[seq % len(schedule)]
            seq += 1
            t0 = time.perf_counter()
            try:
                produced, hit = OPS[name](con, wid, seq, rng, ctx)
                lat = (time.perf_counter() - t0) * 1000.0
            except sqlite3.Error as exc:
                err_by[name] = err_by.get(name, 0) + 1
                if len(err_sample) < 3:
                    err_sample.append(f"{name}: {exc}")
                continue
            rec = local.get(name)
            if rec is None:
                rec = local[name] = {"lat": [], "n": 0, "rows": 0, "hits": 0}
            rec["n"] += 1
            rec["rows"] += produced
            if hit:
                rec["hits"] += 1
            if len(rec["lat"]) < RESERVOIR:
                rec["lat"].append(lat)
            else:
                j = rng.randrange(rec["n"])
                if j < RESERVOIR:
                    rec["lat"][j] = lat
    finally:
        con.close()
    return local, err_by, err_sample


def run_phase(title: str, schedule: list[str], ctx: Ctx,
              concurrency: int, duration: int, seed: int):
    print(f"\n== {title} :: 并发 {concurrency} × {duration}s ==")
    deadline = time.perf_counter() + duration
    t0 = time.perf_counter()
    cpu0 = time.process_time()
    merged: dict[str, dict] = {}
    err_by: dict[str, int] = {}
    err_sample: list[str] = []
    with ThreadPoolExecutor(max_workers=concurrency) as ex:
        futs = [ex.submit(worker, wid, ctx, schedule, deadline, seed)
                for wid in range(concurrency)]
        for fut in futs:
            local, errs, sample = fut.result()
            for name, rec in local.items():
                m = merged.setdefault(name, {"lat": [], "n": 0, "rows": 0, "hits": 0})
                m["lat"].extend(rec["lat"])
                m["n"] += rec["n"]
                m["rows"] += rec["rows"]
                m["hits"] += rec["hits"]
            for name, c in errs.items():
                err_by[name] = err_by.get(name, 0) + c
            err_sample.extend(sample)
    wall = time.perf_counter() - t0
    cpu = time.process_time() - cpu0
    stats: dict[str, dict] = {}
    for name, rec in merged.items():
        lats = sorted(rec["lat"])
        stats[name] = {
            "n": rec["n"],
            "p50": pct(lats, 50),
            "p95": pct(lats, 95),
            "p99": pct(lats, 99),
            "qps": rec["n"] / wall if wall > 0 else 0.0,
            "rows": rec["rows"],
            "rows_per_sec": rec["rows"] / wall if wall > 0 else 0.0,
            "hits": rec["hits"],
            "errors": err_by.get(name, 0),
            "samples": len(lats),
        }
    total_ops = sum(s["n"] for s in stats.values())
    total_err = sum(s["errors"] for s in stats.values())
    return stats, wall, cpu, total_ops, total_err, err_sample


# --------------------------------------------------------------------------- 分页
def pagination(ctx: Ctx, samples: int) -> dict:
    con = open_conn(ctx.db, write=False)
    try:
        total = con.execute("SELECT COUNT(*) FROM fact").fetchone()[0]
        min_id, max_id = con.execute("SELECT MIN(id), MAX(id) FROM fact").fetchone()
        page = ctx.page_size
        intended = (ctx.deep_page - 1) * page
        in_range = intended + page <= total
        offset = intended if in_range else max(0, total - page)

        boundary = con.execute(
            "SELECT id FROM fact ORDER BY id LIMIT 1 OFFSET ?", (offset,)).fetchone()
        cursor = boundary[0] if boundary else max_id

        def timeit(sql, params, count=samples):
            lats = []
            for _ in range(count):
                t0 = time.perf_counter()
                con.execute(sql, params).fetchall()
                lats.append((time.perf_counter() - t0) * 1000.0)
            lats.sort()
            return lats

        # 预热一次，避免首次连接/页缓存造成的离群值
        con.execute("SELECT id FROM fact ORDER BY id LIMIT ? OFFSET ?", (page, offset)).fetchall()
        con.execute("SELECT id FROM fact WHERE id > ? ORDER BY id LIMIT ?", (cursor, page)).fetchall()

        off_p1 = timeit(f"{PROBE_SQL} ORDER BY id LIMIT ? OFFSET ?", (page, 0))
        off_deep = timeit(f"{PROBE_SQL} ORDER BY id LIMIT ? OFFSET ?", (page, offset))
        key_p1 = timeit(f"{PROBE_SQL} WHERE id > ? ORDER BY id LIMIT ?", (0, page))
        key_deep = timeit(f"{PROBE_SQL} WHERE id > ? ORDER BY id LIMIT ?", (cursor, page))
    finally:
        con.close()

    def pack(lats: list[float]) -> dict:
        return {
            "n": len(lats),
            "p50": pct(lats, 50),
            "p95": pct(lats, 95),
            "p99": pct(lats, 99),
            "min": lats[0] if lats else float("nan"),
            "max": lats[-1] if lats else float("nan"),
        }

    off_p1_s = pack(off_p1)
    off_deep_s = pack(off_deep)
    key_p1_s = pack(key_p1)
    key_deep_s = pack(key_deep)

    def ratio(a: dict, b: dict, key: str = "p50") -> float:
        base = b.get(key, float("nan"))
        if not base or math.isnan(base) or base <= 0:
            return float("nan")
        return a.get(key, float("nan")) / base

    return {
        "total": total,
        "page_size": page,
        "deep_page": ctx.deep_page,
        "intended_offset": intended,
        "used_offset": offset,
        "in_range": in_range,
        "cursor": cursor,
        "min_id": min_id,
        "max_id": max_id,
        "offset_page1": off_p1_s,
        "offset_deep": off_deep_s,
        "keyset_page1": key_p1_s,
        "keyset_deep": key_deep_s,
        "degrade_offset": ratio(off_deep_s, off_p1_s),
        "degrade_offset_p95": ratio(off_deep_s, off_p1_s, "p95"),
        "degrade_keyset": ratio(key_deep_s, key_p1_s),
        "degrade_keyset_p95": ratio(key_deep_s, key_p1_s, "p95"),
        "offset_vs_keyset": ratio(off_deep_s, key_deep_s),
        "offset_vs_keyset_p95": ratio(off_deep_s, key_deep_s, "p95"),
    }


# --------------------------------------------------------------------------- 准备
def prepare(db_path: Path, page_size: int, deep_page: int) -> tuple[Ctx, dict]:
    con = sqlite3.connect(str(db_path))
    con.execute("PRAGMA busy_timeout=15000")
    counts = {}
    for t in TABLES:
        counts[t] = con.execute(f"SELECT COUNT(*) FROM {t}").fetchone()[0]
    if counts.get("fact", 0) < 1000:
        raise SystemExit("[FAIL] fact 表行数过少，请先跑 "
                         "python scripts/gen-perf-data.py --rows 100000")

    ctx = Ctx(str(db_path), page_size, deep_page)
    ctx.point_min, ctx.point_max = con.execute(
        "SELECT MIN(id), MAX(id) FROM fact").fetchone()

    all_projects = [r[0] for r in con.execute("SELECT id FROM project ORDER BY id")]
    if not all_projects:
        raise SystemExit("[FAIL] project 表为空")
    sample_n = min(200, len(all_projects))
    step = max(1, len(all_projects) // sample_n)
    ctx.projects = all_projects[::step][:sample_n]

    for p in ctx.projects:
        lo, hi = con.execute(
            "SELECT MIN(created_at), MAX(created_at) FROM finding WHERE project_id = ?",
            (p,)).fetchone()
        if lo and hi:
            # 用项目自身时间跨度的一段（60%）作为范围条件，保证走复合索引
            lo_dt = datetime.fromisoformat(lo.replace("Z", "+00:00"))
            hi_dt = datetime.fromisoformat(hi.replace("Z", "+00:00"))
            span = hi_dt - lo_dt
            ctx.bounds[p] = (lo, (lo_dt + span * 0.6).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z")
    ctx.projects = [p for p in ctx.projects if p in ctx.bounds]

    actions = [r[0] for r in con.execute("SELECT DISTINCT action FROM audit_event")]
    at_min, at_max = con.execute("SELECT MIN(at), MAX(at) FROM audit_event").fetchone()
    if actions and at_min and at_max:
        lo_dt = datetime.fromisoformat(at_min.replace("Z", "+00:00"))
        hi_dt = datetime.fromisoformat(at_max.replace("Z", "+00:00"))
        span = hi_dt - lo_dt
        usable = max(timedelta(seconds=1), span - timedelta(days=30))
        for idx, action in enumerate(actions):
            for k in range(8):
                start = lo_dt + usable * ((idx * 8 + k) / max(1, len(actions) * 8))
                end = min(hi_dt, start + timedelta(days=30))
                fmt = "%Y-%m-%dT%H:%M:%S.%f"
                ctx.audit_windows.append((action, start.strftime(fmt)[:-3] + "Z",
                                          end.strftime(fmt)[:-3] + "Z"))
    con.close()

    if not ctx.audit_windows:
        raise SystemExit("[FAIL] audit_event 表为空或时间字段缺失")
    return ctx, counts


def explain_plans(db_path: Path, ctx: Ctx) -> list[tuple[str, str]]:
    con = sqlite3.connect(str(db_path))
    con.execute("PRAGMA busy_timeout=15000")
    p = ctx.projects[0]
    lo, hi = ctx.bounds[p]
    action, alo, ahi = ctx.audit_windows[0]
    queries = [
        ("主键点查", POINT_SQL, (ctx.point_min,)),
        ("范围查 项目+时间", RANGE_FINDING_SQL, (p, lo, hi)),
        ("范围查 动作+时间", RANGE_AUDIT_SQL, (action, alo, ahi)),
        ("offset 深页", f"{PROBE_SQL} ORDER BY id LIMIT ? OFFSET ?",
         (ctx.page_size, (ctx.deep_page - 1) * ctx.page_size)),
        ("keyset 深页", f"{PROBE_SQL} WHERE id > ? ORDER BY id LIMIT ?",
         (ctx.point_min, ctx.page_size)),
    ]
    out = []
    for label, sql, params in queries:
        rows = con.execute("EXPLAIN QUERY PLAN " + sql, params).fetchall()
        detail = " | ".join(str(r[3]) for r in rows)
        out.append((label, detail))
    con.close()
    return out


# --------------------------------------------------------------------------- 展示
def print_stats(stats: dict[str, dict], wall: float) -> None:
    rows = []
    for name in ("point", "range_finding", "range_audit", "write"):
        s = stats.get(name)
        if not s:
            continue
        rate = (f"{s['rows_per_sec']:,.0f} 行/秒" if name == "write"
                else f"{s['qps']:,.0f}")
        rows.append([
            LABELS[name],
            human_int(s["n"]),
            f"{s['p50']:.3f}",
            f"{s['p95']:.3f}",
            f"{s['p99']:.3f}",
            rate,
            human_int(s["errors"]),
        ])
    print_table(["类别", "样本", "P50ms", "P95ms", "P99ms", "QPS/速率", "错误"], rows)
    print(f"  实测墙钟 {wall:.2f}s；分位数按每类有效样本计算（单线程最多保留 {RESERVOIR:,} 条）。")


def print_pagination(pg: dict) -> None:
    print(f"\n[3] 游标分页 vs OFFSET（fact 表，page_size={pg['page_size']}）")
    note = "有效页" if pg["in_range"] else "越过末尾，已按最后一页测（数据量不足第 1 万页）"
    print(f"  数据行数 : {human_int(pg['total'])}    "
          f"第 {pg['deep_page']:,} 页 offset = {human_int(pg['intended_offset'])}（{note}）")
    print(f"  实际 offset = {human_int(pg['used_offset'])}（等效第 "
          f"{pg['used_offset'] // pg['page_size'] + 1:,} 页）；keyset 游标 id = {pg['cursor']}")
    rows = [
        ["offset 第 1 页", human_int(pg["offset_page1"]["n"]),
         f"{pg['offset_page1']['p50']:.3f}", f"{pg['offset_page1']['p95']:.3f}",
         f"{pg['offset_page1']['p99']:.3f}"],
        [f"offset 第 {pg['deep_page']:,} 页", human_int(pg["offset_deep"]["n"]),
         f"{pg['offset_deep']['p50']:.3f}", f"{pg['offset_deep']['p95']:.3f}",
         f"{pg['offset_deep']['p99']:.3f}"],
        ["keyset 第 1 页", human_int(pg["keyset_page1"]["n"]),
         f"{pg['keyset_page1']['p50']:.3f}", f"{pg['keyset_page1']['p95']:.3f}",
         f"{pg['keyset_page1']['p99']:.3f}"],
        [f"keyset 第 {pg['deep_page']:,} 页", human_int(pg["keyset_deep"]["n"]),
         f"{pg['keyset_deep']['p50']:.3f}", f"{pg['keyset_deep']['p95']:.3f}",
         f"{pg['keyset_deep']['p99']:.3f}"],
    ]
    print_table(["查询", "样本", "P50ms", "P95ms", "P99ms"], rows)
    print(f"  退化倍数（P50）：offset 深页/首页 = {pg['degrade_offset']:.1f}×（P95 {pg['degrade_offset_p95']:.1f}×）；"
          f"keyset 深页/首页 = {pg['degrade_keyset']:.2f}×（P95 {pg['degrade_keyset_p95']:.2f}×）")
    print(f"  >>> 第 {pg['deep_page']:,} 页：offset 是 keyset 的 "
          f"{pg['offset_vs_keyset']:.1f}×（P95 {pg['offset_vs_keyset_p95']:.1f}×）")


def build_verdicts(stats: dict[str, dict], pg: dict | None,
                   total_ops: int, total_err: int) -> list[dict]:
    verdicts: list[dict] = []

    def add(item_id: str, label: str, actual: str, target: str, passed: bool) -> None:
        verdicts.append({"id": item_id, "label": label, "actual": actual,
                         "target": target, "pass": bool(passed)})

    s = stats.get("point")
    if s:
        add("PERF-B13", "主键点查 P95", f"{s['p95']:.3f} ms",
            f"≤ {TARGET_POINT_P95_MS:g} ms（B13 ≤300ms）",
            s["p95"] <= TARGET_POINT_P95_MS)
    for key, label in (("range_finding", "范围查 项目+时间 P95"),
                       ("range_audit", "范围查 动作+时间 P95")):
        s = stats.get(key)
        if s:
            add("PERF-B13", label, f"{s['p95']:.3f} ms",
                f"≤ {TARGET_RANGE_P95_MS:g} ms（B13 ≤300ms）",
                s["p95"] <= TARGET_RANGE_P95_MS)
    if pg:
        add("PERF-B14", "keyset 深页 / 首页（P50）",
            f"{pg['degrade_keyset']:.2f}×",
            f"≤ {TARGET_DEEP_PAGE_RATIO:g}×", pg["degrade_keyset"] <= TARGET_DEEP_PAGE_RATIO)
        add("PERF-B14", "offset 深页 / 首页（退化观察）",
            f"{pg['degrade_offset']:.1f}×", "应显著 > 1×",
            pg["degrade_offset"] > 1.0)
        add("PERF-B14", f"第 {pg['deep_page']:,} 页 offset / keyset",
            f"{pg['offset_vs_keyset']:.1f}×", "仅作证据，越小越好", True)
    s = stats.get("write")
    if s:
        add("PERF-B16", "批量写入速率", f"{s['rows_per_sec']:,.0f} 行/秒",
            f"≥ {TARGET_ROWS_PER_SEC:,.0f} 行/秒", s["rows_per_sec"] >= TARGET_ROWS_PER_SEC)
    if total_ops:
        err_rate = total_err / (total_ops + total_err)
        add("PERF-B19", "并发错误率", f"{err_rate * 100:.3f}%",
            f"< {TARGET_ERROR_RATE * 100:g}%", err_rate < TARGET_ERROR_RATE)
        worst = max((v["p95"] for v in stats.values()), default=float("nan"))
        add("PERF-B19", "各类最大 P95", f"{worst:.3f} ms",
            f"≤ {TARGET_OVERALL_P95_MS:g} ms", worst <= TARGET_OVERALL_P95_MS)
    return verdicts


def main(argv: list[str] | None = None) -> int:
    force_utf8()
    ap = argparse.ArgumentParser(
        description="SQLite 数据层单机压测：点查/范围查/分页/批量写",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    ap.add_argument("--db", default=None,
                    help="SQLite 文件路径（相对仓库根），默认 artifacts/perf/perf.db")
    ap.add_argument("--concurrency", type=int, default=10, help="并发线程数")
    ap.add_argument("--duration", type=int, default=30, help="每个阶段的持续秒数")
    ap.add_argument("--queries", choices=("read", "write", "mixed", "all"),
                    default="all",
                    help="测哪类：读 / 写 / 混合（同时压读写）/ 全部（读、写分阶段，推荐）")
    ap.add_argument("--page-size", type=int, default=20, help="分页每页行数")
    ap.add_argument("--deep-page", type=int, default=10000, help="深分页页码（默认第 1 万页）")
    ap.add_argument("--page-samples", type=int, default=20, help="分页每种写法的采样次数")
    ap.add_argument("--seed", type=int, default=42, help="压测随机种子（影响取样的 id/项目）")
    ap.add_argument("--json", default=None, help="把结果写成 JSON（建议放 artifacts/perf/）")
    args = ap.parse_args(argv)

    db_path = Path(args.db) if args.db else DEFAULT_DB
    if not db_path.is_absolute():
        db_path = ROOT / db_path
    if not db_path.exists():
        print(f"[FAIL] 数据库不存在：{disp(db_path)}")
        print("       先造数：python scripts/gen-perf-data.py --rows 100000")
        return 2
    if args.concurrency < 1 or args.duration < 1:
        print("[FAIL] --concurrency / --duration 必须 ≥ 1")
        return 2

    ctx, counts = prepare(db_path, args.page_size, args.deep_page)

    print("AcceptanceHub 数据层压测（SQLite 单机，自带读写负载）")
    print(f"  数据库   : {disp(db_path)}（{human_bytes(db_bytes(db_path))}）")
    print("  表行数   : " + " / ".join(f"{t}={human_int(counts[t])}" for t in TABLES))
    print(f"  运行参数 : concurrency={args.concurrency} duration={args.duration}s "
          f"queries={args.queries} seed={args.seed}")
    print(f"  环境     : {platform.platform()} / Python {platform.python_version()} / "
          f"SQLite {sqlite3.sqlite_version} / CPU {os.cpu_count()} 核")

    print("\n[执行计划]（证明点查/范围查走索引、offset 深页是全表扫描）")
    for label, detail in explain_plans(db_path, ctx):
        print(f"  {pad(label, 22)}{detail}")

    results: dict[str, dict] = {}
    all_stats: dict[str, dict] = {}
    stages: list[dict] = []

    def absorb(stats: dict[str, dict], wall: float, cpu: float,
               total_ops: int, total_err: int, sample: list[str]) -> None:
        nonlocal all_stats
        all_stats.update(stats)
        stages.append({
            "wall_s": round(wall, 3),
            "cpu_s": round(cpu, 3),
            "cpu_pct": round(cpu / wall * 100.0, 1) if wall > 0 else 0.0,
            "ops": total_ops,
            "errors": total_err,
            "error_samples": sample,
            "classes": {k: {kk: round(vv, 3) if isinstance(vv, float) else vv
                            for kk, vv in v.items()} for k, v in stats.items()},
        })

    # ---- 先跑分页（固定采样，耗时短），再跑并发阶段
    pg = None
    if args.queries in ("read", "mixed", "all"):
        print("\n== [3] 分页对照 ==")
        pg = pagination(ctx, args.page_samples)

    if args.queries == "read":
        stats, wall, cpu, ops, errs, sample = run_phase(
            "[1][2] 读：主键点查 + 复合索引范围查", READ_SCHEDULE, ctx,
            args.concurrency, args.duration, args.seed)
        absorb(stats, wall, cpu, ops, errs, sample)
    elif args.queries == "write":
        setup_probe(db_path)
        stats, wall, cpu, ops, errs, sample = run_phase(
            "[4] 写：1000 行/批", ["write"], ctx,
            args.concurrency, args.duration, args.seed)
        absorb(stats, wall, cpu, ops, errs, sample)
        cleanup_probe(db_path)
    elif args.queries == "mixed":
        setup_probe(db_path)
        stats, wall, cpu, ops, errs, sample = run_phase(
            "[1][2][4] 混合：点查 + 范围查 + 批量写", MIXED_SCHEDULE, ctx,
            args.concurrency, args.duration, args.seed)
        absorb(stats, wall, cpu, ops, errs, sample)
        cleanup_probe(db_path)
    else:  # all
        stats, wall, cpu, ops, errs, sample = run_phase(
            "[1][2] 读：主键点查 + 复合索引范围查", READ_SCHEDULE, ctx,
            args.concurrency, args.duration, args.seed)
        absorb(stats, wall, cpu, ops, errs, sample)
        setup_probe(db_path)
        stats, wall, cpu, ops, errs, sample = run_phase(
            "[4] 写：1000 行/批", ["write"], ctx,
            args.concurrency, args.duration, args.seed)
        absorb(stats, wall, cpu, ops, errs, sample)
        cleanup_probe(db_path)

    print("\n[结果]")
    total_wall = sum(st["wall_s"] for st in stages)
    print_stats(all_stats, total_wall)
    if pg:
        print_pagination(pg)

    total_ops = sum(s["n"] for s in all_stats.values())
    total_err = sum(s["errors"] for s in all_stats.values())
    verdicts = build_verdicts(all_stats, pg, total_ops, total_err)

    print("\n[验收判定]（数据层，非 Web 层）")
    for v in verdicts:
        mark = "PASS" if v["pass"] else "FAIL"
        print(f"  {v['id']}  {pad(v['label'], 30)} 实测 {pad(v['actual'], 24)}"
              f"目标 {pad(v['target'], 22)}{mark}")

    if stages:
        st = stages[-1]
        print(f"\n  进程 CPU 平均占用 {st['cpu_pct']}%（按单核折算，>100% 表示多线程并行）；"
              f"总操作 {human_int(total_ops)}，错误 {human_int(total_err)}。")
    print("\n  说明：本脚本只验数据层。Web 层并发（HTTP QPS、连接池、429）"
          "需后端就绪后用 k6/JMeter 压，见 docs/性能验收方法_V0.1.md。")

    if args.json:
        out_path = Path(args.json)
        if not out_path.is_absolute():
            out_path = ROOT / out_path
        out_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "db": disp(db_path),
            "db_bytes": db_bytes(db_path),
            "counts": counts,
            "args": {
                "concurrency": args.concurrency,
                "duration": args.duration,
                "queries": args.queries,
                "page_size": args.page_size,
                "deep_page": args.deep_page,
                "seed": args.seed,
            },
            "env": {
                "python": platform.python_version(),
                "sqlite": sqlite3.sqlite_version,
                "platform": platform.platform(),
                "cpu_count": os.cpu_count(),
            },
            "stages": stages,
            "pagination": pg,
            "verdicts": verdicts,
            "totals": {"ops": total_ops, "errors": total_err},
        }
        out_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2),
                            encoding="utf-8")
        print(f"  证据 JSON：{disp(out_path)}")

    return 0 if all(v["pass"] for v in verdicts) else 1


# --------------------------------------------------------------------------- 写探针表
def setup_probe(db_path: Path) -> None:
    con = sqlite3.connect(str(db_path))
    try:
        con.execute("PRAGMA busy_timeout=15000")
        con.execute(CREATE_PROBE)
        con.execute("DELETE FROM perf_write_probe")
        con.commit()
    finally:
        con.close()


def cleanup_probe(db_path: Path) -> None:
    con = sqlite3.connect(str(db_path))
    try:
        con.execute("PRAGMA busy_timeout=15000")
        con.execute("DELETE FROM perf_write_probe")
        con.commit()
        con.execute("PRAGMA wal_checkpoint(TRUNCATE)")
    except sqlite3.Error:
        pass
    finally:
        con.close()


if __name__ == "__main__":
    sys.exit(main())
