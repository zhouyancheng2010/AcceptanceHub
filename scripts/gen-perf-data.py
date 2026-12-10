#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""AcceptanceHub 百万级性能造数脚本（自包含，仅用 Python 标准库）。

目的
----
在**后端（C++）尚未就绪**的前提下，先把"数据层"的百万级底座造出来，
供 ``scripts/perf-smoke.py`` 做单机读写压测，对齐
``docs/形态基线_V0.1.csv`` 中 PERF-B13（百万行带索引查询）、
PERF-B14（游标分页）、PERF-B16（批量写入）的取证要求。

约束
----
* 表名 / 字段名与 ``db/001_core.sql`` 保持一致；**不解析 SQL**，
  这里只写等价的最小表结构（含同类索引）。
* 造数阶段为吞吐关闭外键检查（DDL 中仍保留 REFERENCES 声明）。
* WAL + ``synchronous=NORMAL``，每 5000 行提交一次事务。
* 可复现：同一 ``--seed`` 生成同一份数据（sha256 / 时间戳 / 伪随机序列均可复现）。

用法
----
    python scripts/gen-perf-data.py --rows 1000000
    python scripts/gen-perf-data.py --rows 100000
    python scripts/gen-perf-data.py --verify
    python scripts/gen-perf-data.py --rows 1000000 --db artifacts/perf/perf.db

产物默认落在 ``artifacts/perf/perf.db``（``artifacts/`` 已被路径门禁排除）。
**该文件不要提交进仓库**：当前 ``.gitignore`` 只忽略了
``artifacts/chrome-cdp-profile/``，提交前请确认没有 ``git add artifacts/``，
或自行在 ``.gitignore`` 增加一行 ``artifacts/perf/``。
"""

from __future__ import annotations

import argparse
import hashlib
import sqlite3
import sys
import time
from datetime import datetime, timedelta, timezone
from pathlib import Path

# --------------------------------------------------------------------------- 常量
ROOT = Path(__file__).resolve().parents[1]
DEFAULT_DB = ROOT / "artifacts" / "perf" / "perf.db"

BATCH_ROWS = 5000          # 每 5000 行一次事务提交（与验收要求一致）
TIME_POOL_SIZE = 20000     # 时间戳字符串池，避免逐行 strftime
BASE_TS = datetime(2024, 1, 1, tzinfo=timezone.utc)
SPAN_DAYS = 730            # 数据时间跨度：2 年
TABLES = ("project", "candidate", "evidence", "fact", "finding", "audit_event")

# 与 001_core.sql 对齐的最小结构。
# 差异（有意为之，文档中已说明）：
#   1. 省略 finding_candidate / signature / freeze_window 等与压测无关的表；
#   2. 省略 uq_finding_natural（批量造数无业务意义）；
#   3. 额外增加 idx_finding_project_time，用于 PERF-B13 的"项目 + 时间"复合范围查。
SCHEMA = """
CREATE TABLE IF NOT EXISTS schema_meta (
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS project (
  id          TEXT PRIMARY KEY,
  name        TEXT NOT NULL,
  kind        TEXT NOT NULL DEFAULT '',
  form        TEXT NOT NULL DEFAULT '',
  created_at  TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS candidate (
  id            TEXT PRIMARY KEY,
  project_id    TEXT NOT NULL REFERENCES project(id),
  version       TEXT NOT NULL,
  sha256        TEXT NOT NULL,
  built_at      TEXT,
  env_json      TEXT NOT NULL DEFAULT '{}',
  status        TEXT NOT NULL DEFAULT 'draft'
                CHECK (status IN ('draft','frozen','superseded')),
  frozen_at     TEXT,
  version_no    INTEGER NOT NULL DEFAULT 1,
  UNIQUE (project_id, version),
  UNIQUE (sha256)
);

CREATE TABLE IF NOT EXISTS evidence (
  id              TEXT PRIMARY KEY,
  sha256          TEXT NOT NULL UNIQUE,
  bytes           INTEGER NOT NULL,
  mime            TEXT NOT NULL DEFAULT '',
  orig_name       TEXT NOT NULL DEFAULT '',
  origin_project  TEXT NOT NULL REFERENCES project(id),
  candidate_id    TEXT REFERENCES candidate(id),
  role            TEXT NOT NULL CHECK (role IN ('dev','wb','bb','qs','probe')),
  sensitivity     TEXT NOT NULL DEFAULT 'internal'
                  CHECK (sensitivity IN ('public','internal','sensitive','customer')),
  server_at       TEXT NOT NULL,
  client_at       TEXT NOT NULL DEFAULT '',
  skew_ms         INTEGER NOT NULL DEFAULT 0,
  version_no      INTEGER NOT NULL DEFAULT 1,
  orphan          INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_evidence_cand ON evidence(candidate_id);

CREATE TABLE IF NOT EXISTS fact (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  candidate_id  TEXT NOT NULL REFERENCES candidate(id),
  subject       TEXT NOT NULL,
  predicate     TEXT NOT NULL,
  value_type    TEXT NOT NULL CHECK (value_type IN ('bool','int','number','string','enum','json')),
  value_json    TEXT NOT NULL,
  probe         TEXT NOT NULL,
  probe_version TEXT NOT NULL DEFAULT '',
  evidence_id   TEXT REFERENCES evidence(id),
  trace         TEXT NOT NULL DEFAULT '',
  confidence    REAL NOT NULL DEFAULT 1.0 CHECK (confidence >= 0 AND confidence <= 1),
  server_at     TEXT NOT NULL,
  client_at     TEXT NOT NULL DEFAULT '',
  skew_ms       INTEGER NOT NULL DEFAULT 0,
  conflict      INTEGER NOT NULL DEFAULT 0,
  UNIQUE (candidate_id, subject, predicate, server_at)
);
CREATE INDEX IF NOT EXISTS idx_fact_lookup ON fact(candidate_id, subject, predicate, server_at DESC);

CREATE TABLE IF NOT EXISTS finding (
  id            TEXT PRIMARY KEY,
  project_id    TEXT NOT NULL REFERENCES project(id),
  title         TEXT NOT NULL,
  sev           TEXT NOT NULL CHECK (sev IN ('P0','P1','P2','P3')),
  stage         TEXT NOT NULL DEFAULT 'open'
                CHECK (stage IN ('open','fixing','reverify','disputed','closed','waived')),
  rule_id       TEXT NOT NULL DEFAULT '',
  clause_id     TEXT NOT NULL DEFAULT '',
  facts_json    TEXT NOT NULL DEFAULT '[]',
  fact_note     TEXT NOT NULL DEFAULT '',
  fix_note      TEXT NOT NULL DEFAULT '',
  verdict_note  TEXT NOT NULL DEFAULT '',
  owner         TEXT NOT NULL DEFAULT '',
  due_at        TEXT NOT NULL DEFAULT '',
  created_at    TEXT NOT NULL,
  version_no    INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX IF NOT EXISTS idx_finding_sev ON finding(sev, stage);
CREATE INDEX IF NOT EXISTS idx_finding_project_time ON finding(project_id, created_at);

CREATE TABLE IF NOT EXISTS audit_event (
  seq        INTEGER PRIMARY KEY AUTOINCREMENT,
  prev_hash  TEXT NOT NULL,
  hash       TEXT NOT NULL,
  at         TEXT NOT NULL,
  actor      TEXT NOT NULL,
  role       TEXT NOT NULL,
  action     TEXT NOT NULL,
  target     TEXT NOT NULL DEFAULT '',
  detail     TEXT NOT NULL DEFAULT '',
  server_at  TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_audit_action ON audit_event(action, at);

CREATE TRIGGER IF NOT EXISTS trg_audit_no_update
BEFORE UPDATE ON audit_event
BEGIN
  SELECT RAISE(ABORT, 'audit_event is append-only');
END;

CREATE TRIGGER IF NOT EXISTS trg_audit_no_delete
BEFORE DELETE ON audit_event
BEGIN
  SELECT RAISE(ABORT, 'audit_event is append-only');
END;
"""

INSERT_PROJECT = "INSERT INTO project(id,name,kind,form,created_at) VALUES (?,?,?,?,?)"
INSERT_CANDIDATE = (
    "INSERT INTO candidate(id,project_id,version,sha256,built_at,env_json,status,frozen_at,version_no) "
    "VALUES (?,?,?,?,?,?,?,?,?)"
)
INSERT_EVIDENCE = (
    "INSERT INTO evidence(id,sha256,bytes,mime,orig_name,origin_project,candidate_id,role,"
    "sensitivity,server_at,client_at,skew_ms,version_no,orphan) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)"
)
INSERT_FACT = (
    "INSERT INTO fact(candidate_id,subject,predicate,value_type,value_json,probe,probe_version,"
    "evidence_id,trace,confidence,server_at,client_at,skew_ms,conflict) "
    "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)"
)
INSERT_FINDING = (
    "INSERT INTO finding(id,project_id,title,sev,stage,rule_id,clause_id,facts_json,fact_note,"
    "fix_note,verdict_note,owner,due_at,created_at,version_no) "
    "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"
)
INSERT_AUDIT = (
    "INSERT INTO audit_event(seq,prev_hash,hash,at,actor,role,action,target,detail,server_at) "
    "VALUES (?,?,?,?,?,?,?,?,?,?)"
)

PREDICATES = (
    ("exists", "bool"),
    ("equals", "string"),
    ("count_le", "int"),
    ("sha256_match", "string"),
    ("route_ok", "bool"),
    ("enabled", "bool"),
    ("score", "number"),
    ("tags", "json"),
)
AUDIT_ACTIONS = (
    "finding.opened", "finding.closed", "signature.created", "candidate.frozen",
    "evidence.uploaded", "gate.failed", "gate.passed", "fact.claimed",
)
ROLES = ("dev", "wb", "bb", "qs", "probe")


# --------------------------------------------------------------------------- 工具
def force_utf8() -> None:
    """Windows 控制台默认 GBK，强制 UTF-8 以便输出中文与 ≤/× 等符号。"""
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass


def iso(dt: datetime) -> str:
    return dt.strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def build_time_pool() -> list[str]:
    total_ms = SPAN_DAYS * 86400 * 1000
    step = max(1, total_ms // TIME_POOL_SIZE)
    return [iso(BASE_TS + timedelta(milliseconds=i * step)) for i in range(TIME_POOL_SIZE)]


def plan_counts(rows: int) -> dict[str, int]:
    """按 100 万行基准等比缩放：项目=1万、候选=10万、事实=100万、缺口=50万、审计=100万。"""
    return {
        "project": max(1, rows // 100),
        "candidate": max(1, rows // 10),
        "evidence": max(1, rows // 10),
        "fact": rows,
        "finding": max(1, rows // 2),
        "audit_event": rows,
    }


def human_int(n: int) -> str:
    return f"{n:,}"


def human_bytes(n: int) -> str:
    units = ("B", "KB", "MB", "GB")
    v = float(n)
    for u in units:
        if v < 1024 or u == units[-1]:
            return f"{v:.1f} {u}"
        v /= 1024
    return f"{v:.1f} GB"


def disp(path: Path) -> str:
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except Exception:
        return str(path)


# --------------------------------------------------------------------------- 造数
def gen_projects(n: int, pool: list[str]):
    kinds = ("教育", "内部工具", "平台", "数据")
    forms = ("Web", "桌面", "API")
    for i in range(n):
        yield (f"P{i:06d}", f"项目-{i:06d}", kinds[i % 4], forms[i % 3],
               pool[i % len(pool)])


def gen_candidates(n: int, n_proj: int, pool: list[str], seed: int):
    """候选 = 项目 × 版本；版本号由 i//n_proj 推出，保证 (project, version) 唯一。"""
    for i in range(n):
        p = i % n_proj
        ver_idx = i // n_proj
        proj = f"P{p:06d}"
        frozen = ver_idx % 5 == 0
        yield (
            f"C-{proj}-{ver_idx:03d}", proj, f"1.0.{ver_idx}",
            hashlib.sha256(f"{seed}:cand:{i}".encode()).hexdigest(),
            pool[(i * 7) % len(pool)],
            '{"os":"win11","arch":"x64","python":"3.13"}',
            "frozen" if frozen else "draft",
            pool[(i * 13) % len(pool)] if frozen else None,
            1,
        )


def gen_evidence(n: int, n_cand: int, n_proj: int, pool: list[str], seed: int):
    sens = ("public", "internal", "internal", "sensitive", "customer")
    for i in range(n):
        c = i % n_cand
        p = c % n_proj
        ver_idx = c // n_proj
        yield (
            f"EV-{i:07d}",
            hashlib.sha256(f"{seed}:ev:{i}".encode()).hexdigest(),
            1024 + (i * 37) % 5_000_000,
            "application/octet-stream",
            f"evidence-{i:07d}.bin",
            f"P{p:06d}",
            f"C-P{p:06d}-{ver_idx:03d}",
            ROLES[i % len(ROLES)],
            sens[i % len(sens)],
            pool[(i * 3) % len(pool)],
            "",
            0,
            1,
            0,
        )


def gen_facts(rows: int, n_cand: int, n_proj: int, n_ev: int,
              pool: list[str], seed: int):
    """事实表：逐行生成，但把能预计算的字符串全部池化，避免百万次格式化。

    伪随机用内联 LCG（乘法 + 取低位），比 random.randrange 省掉多次函数调用，
    且完全由 seed 决定 —— 同一 seed 数据一致。
    """
    n_pool = len(pool)
    probes = ("http.probe", "route.scan", "fs.walk", "db.query")
    per_cand = max(1, rows // max(1, n_cand))
    subjects = (tuple(f"cap:{k:04d}" for k in range(400))
                if per_cand <= 400 else None)   # 每候选事实数 >400 时改用全局唯一 subject
    cand_ids = [f"C-P{c % n_proj:06d}-{c // n_proj:03d}" for c in range(n_cand)]
    ev_ids = [f"EV-{k:07d}" for k in range(n_ev)]
    int_vals = tuple(str(k) for k in range(1000))
    num_vals = tuple("%.4f" % (k / 1000.0) for k in range(1000))
    bool_vals = ("true", "false")
    json_vals = tuple('{"k":%d}' % k for k in range(10))
    conf_vals = tuple(0.500 + k / 2000.0 for k in range(1000))
    h = seed & 0x7FFFFFFF
    for i in range(rows):
        h = (h * 1103515245 + 12345) & 0x7FFFFFFF
        r = h >> 8
        k = i & 7
        pred, vtype = PREDICATES[k]
        if k in (0, 4, 5):
            value = bool_vals[(i >> 1) & 1]
        elif k == 2:
            value = int_vals[i % 1000]
        elif k == 6:
            value = num_vals[r % 1000]
        elif k == 7:
            value = json_vals[i % 10]
        else:
            value = '"v-%07d"' % i
        subject = "cap:%07d" % i if subjects is None else subjects[i % 400]
        c = (i * n_cand) // rows
        has_client = i % 10 == 0
        yield (
            cand_ids[c],                       # candidate_id
            subject,
            pred,
            vtype,
            value,
            probes[i & 3],
            "1.2.0",
            ev_ids[i % n_ev],
            ("req:%07d" % i) if (i % 17 == 0) else "",
            conf_vals[r % 1000],
            pool[r % n_pool],
            pool[(r >> 7) % n_pool] if has_client else "",
            (r % 1000) - 500 if has_client else 0,
            1 if i % 97 == 0 else 0,
        )


def gen_findings(n: int, n_proj: int, pool: list[str], seed: int):
    n_pool = len(pool)
    sev = ("P0", "P1", "P1", "P2", "P2", "P3")
    stage = ("open", "open", "fixing", "reverify", "disputed", "closed")
    titles = ("缺证据链", "接口无鉴权", "断言不可复核", "时区不一致", "导出无流式", "文案缺主语")
    owners = tuple(f"user-{k:05d}" for k in range(5000))
    per_proj = max(1, n // n_proj)
    rules = tuple(f"R{k:04d}" for k in range(per_proj))
    clauses = tuple(f"CL-{k:04d}" for k in range(499))
    h = seed & 0x7FFFFFFF
    for i in range(n):
        h = (h * 1103515245 + 12345) & 0x7FFFFFFF
        p = i % n_proj
        yield (
            f"F-{i:07d}",
            f"P{p:06d}",
            f"{titles[i % 6]}-{i:07d}",
            sev[i % 6],
            stage[i % 6],
            rules[i // n_proj],
            clauses[(i * 7) % 499],
            "[]",
            "",
            "",
            "",
            owners[i % 5000],
            "",
            pool[(h >> 8) % n_pool],
            1,
        )


def gen_audit(n: int, pool: list[str], seed: int):
    """真正的哈希链：hash = sha256(prev|at|actor|role|action|target)。"""
    n_pool = len(pool)
    actors = tuple(f"user-{k:05d}" for k in range(5000))
    targets = tuple(f"F-{k:07d}" for k in range(1000))
    detail = '{"ok":true,"src":"gen"}'
    h = seed & 0x7FFFFFFF
    prev = "0" * 64
    for i in range(1, n + 1):
        h = (h * 1103515245 + 12345) & 0x7FFFFFFF
        at = pool[(h >> 8) % n_pool]
        actor = actors[i % 5000]
        role = ROLES[i % 5]
        action = AUDIT_ACTIONS[i % 8]
        target = targets[i % 1000]
        digest = hashlib.sha256(
            f"{prev}|{at}|{actor}|{role}|{action}|{target}".encode()
        ).hexdigest()
        yield (i, prev, digest, at, actor, role, action, target, detail, at)
        prev = digest


def run_batches(conn: sqlite3.Connection, label: str, sql: str, rows_iter, expected: int) -> int:
    """按 BATCH_ROWS 分批 executemany + commit，打印行数与速率。"""
    t0 = time.perf_counter()
    done = 0
    batch: list[tuple] = []
    for row in rows_iter:
        batch.append(row)
        if len(batch) >= BATCH_ROWS:
            conn.executemany(sql, batch)
            conn.commit()
            done += len(batch)
            batch.clear()
    if batch:
        conn.executemany(sql, batch)
        conn.commit()
        done += len(batch)
        batch.clear()
    dt = time.perf_counter() - t0
    rate = done / dt if dt > 0 else 0.0
    print(f"  {label:<12} {human_int(done):>12} 行  {dt:>9.2f}s  {rate:>14,.0f} 行/秒")
    if done != expected:
        raise SystemExit(f"[FAIL] {label} 行数不符：期望 {expected:,}，实际 {done:,}")
    return done


# --------------------------------------------------------------------------- 数据库
def open_for_build(db_path: Path) -> sqlite3.Connection:
    db_path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(db_path))
    conn.execute("PRAGMA journal_mode=WAL")
    conn.execute("PRAGMA synchronous=NORMAL")
    conn.execute("PRAGMA temp_store=MEMORY")
    conn.execute("PRAGMA cache_size=-65536")         # 64 MB page cache
    conn.execute("PRAGMA mmap_size=134217728")       # 128 MB mmap
    conn.execute("PRAGMA wal_autocheckpoint=20000")  # 批量导入期少做 checkpoint
    conn.execute("PRAGMA busy_timeout=15000")
    conn.execute("PRAGMA foreign_keys=OFF")          # 造数期关闭，换吞吐
    return conn


def db_marker(conn: sqlite3.Connection) -> str:
    """返回 new / perf / foreign，避免误删用户自己的库。"""
    has_meta = conn.execute(
        "SELECT 1 FROM sqlite_master WHERE type='table' AND name='schema_meta'"
    ).fetchone()
    if not has_meta:
        return "new"
    row = conn.execute("SELECT value FROM schema_meta WHERE key='perf_dataset'").fetchone()
    return "perf" if row and row[0] == "1" else "foreign"


def remove_db_files(db_path: Path) -> None:
    """重建时直接删文件：比逐表 DROP（大库上会慢到几十秒）快得多。"""
    for suffix in ("", "-wal", "-shm"):
        p = Path(str(db_path) + suffix)
        if p.exists():
            p.unlink()


def table_counts(conn: sqlite3.Connection) -> dict[str, int]:
    out: dict[str, int] = {}
    for t in TABLES:
        try:
            out[t] = conn.execute(f"SELECT COUNT(*) FROM {t}").fetchone()[0]
        except sqlite3.Error:
            out[t] = -1
    return out


def file_bytes(db_path: Path) -> int:
    total = 0
    for suffix in ("", "-wal", "-shm"):
        p = Path(str(db_path) + suffix)
        if p.exists():
            total += p.stat().st_size
    return total


# --------------------------------------------------------------------------- verify
def verify(db_path: Path, rows: int | None) -> int:
    print("== 校验（只统计行数，不重建、不写入）==")
    print(f"数据库 : {disp(db_path)}")
    if not db_path.exists():
        print(f"[FAIL] 数据库不存在：{disp(db_path)}")
        print("       先运行：python scripts/gen-perf-data.py --rows 100000")
        return 2

    conn = sqlite3.connect(str(db_path))
    try:
        conn.execute("PRAGMA busy_timeout=15000")
        counts = table_counts(conn)
    finally:
        conn.close()

    print(f"大小   : {human_bytes(file_bytes(db_path))}")
    print()
    print(f"  {'表名':<12}{'行数':>14}")
    print(f"  {'-' * 12}{'-' * 14}")
    total = 0
    for t in TABLES:
        n = counts[t]
        if n >= 0:
            total += n
        print(f"  {t:<12}{(human_int(n) if n >= 0 else '缺失'):>14}")
    print(f"  {'-' * 12}{'-' * 14}")
    print(f"  {'合计':<12}{human_int(total):>14}")

    if rows is not None:
        expected = plan_counts(rows)
        bad = [f"{t}: 期望 {expected[t]:,} 实际 {counts[t]:,}"
               for t in TABLES if counts[t] != expected[t]]
        print()
        if bad:
            print(f"[FAIL] 与 --rows {rows:,} 的期望不一致：")
            for line in bad:
                print(f"  - {line}")
            return 1
        print(f"[PASS] 行数与 --rows {rows:,} 的期望完全一致")
    else:
        print()
        print("提示：加 --rows N 可按同样比例核对期望行数。")
    return 0


# --------------------------------------------------------------------------- 主流程
def build(db_path: Path, rows: int, seed: int) -> int:
    counts = plan_counts(rows)
    pool = build_time_pool()
    n_proj = counts["project"]
    n_cand = counts["candidate"]
    n_ev = counts["evidence"]

    db_path.parent.mkdir(parents=True, exist_ok=True)
    if db_path.exists():
        probe = sqlite3.connect(str(db_path))
        try:
            marker = db_marker(probe)
        finally:
            probe.close()
        if marker == "foreign":
            print(f"[FAIL] {disp(db_path)} 不是本脚本生成的库（缺少 schema_meta.perf_dataset=1），"
                  "拒绝覆盖。请换 --db 或手工删除该文件。")
            return 2
        print(f"检测到已有 perf 数据，重建：{disp(db_path)}")
        remove_db_files(db_path)

    conn = open_for_build(db_path)
    try:
        conn.executescript(SCHEMA)
        conn.executemany(
            "INSERT INTO schema_meta(key,value) VALUES (?,?)",
            [
                ("schema_version", "1"),
                ("metrics_version", "1"),
                ("perf_dataset", "1"),
                ("perf_seed", str(seed)),
                ("perf_rows", str(rows)),
                ("perf_generated_at", iso(datetime.now(timezone.utc))),
            ],
        )
        conn.commit()

        print(f"\n== 造数开始 ==  rows={human_int(rows)}  seed={seed}  db={disp(db_path)}")
        print(f"  {'表':<12}{'行数':>12}  {'耗时':>9}  {'速率':>14}")
        t_all = time.perf_counter()

        run_batches(conn, "project", INSERT_PROJECT,
                    gen_projects(n_proj, pool), counts["project"])
        run_batches(conn, "candidate", INSERT_CANDIDATE,
                    gen_candidates(n_cand, n_proj, pool, seed), counts["candidate"])
        run_batches(conn, "evidence", INSERT_EVIDENCE,
                    gen_evidence(n_ev, n_cand, n_proj, pool, seed), counts["evidence"])
        run_batches(conn, "fact", INSERT_FACT,
                    gen_facts(rows, n_cand, n_proj, n_ev, pool, seed), counts["fact"])
        run_batches(conn, "finding", INSERT_FINDING,
                    gen_findings(counts["finding"], n_proj, pool, seed), counts["finding"])
        run_batches(conn, "audit_event", INSERT_AUDIT,
                    gen_audit(counts["audit_event"], pool, seed), counts["audit_event"])

        conn.commit()
        print("\n  统计信息：ANALYZE ...", end="", flush=True)
        t_an = time.perf_counter()
        conn.execute("ANALYZE")
        conn.execute("PRAGMA optimize")
        conn.commit()
        print(f" 完成（{time.perf_counter() - t_an:.2f}s）")
        conn.execute("PRAGMA wal_checkpoint(TRUNCATE)")

        elapsed = time.perf_counter() - t_all
        actual = table_counts(conn)
    finally:
        conn.close()

    total_rows = sum(v for v in actual.values() if v > 0)
    print("\n== 造数完成 ==")
    print(f"  数据库     : {disp(db_path)}")
    print(f"  文件大小   : {human_bytes(file_bytes(db_path))}")
    print(f"  总耗时     : {elapsed:.2f}s（含建索引与 ANALYZE）")
    print(f"  总写入     : {human_int(total_rows)} 行  ≈ {total_rows / elapsed:,.0f} 行/秒")
    print()
    print(f"  {'表名':<12}{'实际行数':>14}{'期望行数':>14}")
    print(f"  {'-' * 12}{'-' * 14}{'-' * 14}")
    for t in TABLES:
        flag = "" if actual[t] == counts[t] else "  <- 不一致"
        print(f"  {t:<12}{human_int(actual[t]):>14}{human_int(counts[t]):>14}{flag}")
    print()
    print("  复现命令：python scripts/gen-perf-data.py "
          f"--rows {rows} --seed {seed} --db {disp(db_path)}")
    print("  下一步  ：python scripts/perf-smoke.py "
          f"--db {disp(db_path)} --duration 30")
    print("  注意    ：artifacts/perf/ 下的 .db 不要提交进仓库"
          "（.gitignore 目前未覆盖该目录，提交前确认不要 git add artifacts/）。")

    bad = [t for t in TABLES if actual[t] != counts[t]]
    return 1 if bad else 0


def main(argv: list[str] | None = None) -> int:
    force_utf8()
    ap = argparse.ArgumentParser(
        description="生成百万级性能造数库（SQLite，仅标准库，可复现）",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    ap.add_argument("--rows", type=int, default=None,
                    help="fact 行数；其余表按比例缩放（默认 1000000）")
    ap.add_argument("--db", default=None,
                    help="SQLite 文件路径（相对仓库根），默认 artifacts/perf/perf.db")
    ap.add_argument("--seed", type=int, default=42, help="随机种子，保证可复现")
    ap.add_argument("--verify", action="store_true",
                    help="只统计行数，不重建；配合 --rows 可核对期望")
    args = ap.parse_args(argv)

    db_path = Path(args.db) if args.db else DEFAULT_DB
    if not db_path.is_absolute():
        db_path = ROOT / db_path

    if args.verify:
        return verify(db_path, args.rows)

    rows = args.rows if args.rows is not None else 1_000_000
    if rows < 100:
        print("[FAIL] --rows 至少 100（否则项目/候选表无法按比例生成）")
        return 2
    return build(db_path, rows, args.seed)


if __name__ == "__main__":
    sys.exit(main())
