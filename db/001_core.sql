-- AcceptanceHub 核心表结构 v0.1
-- 覆盖架构审计的五条地基：事实模型 / 审计链 / 乐观锁 / 时间权威 / 插件宿主
-- SQLite 3.40+ ；WAL；外键开启

PRAGMA journal_mode = WAL;
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;

-- ------------------------------------------------------------------ 元数据
CREATE TABLE IF NOT EXISTS schema_meta (
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
);
INSERT OR IGNORE INTO schema_meta(key, value) VALUES ('schema_version', '1');
INSERT OR IGNORE INTO schema_meta(key, value) VALUES ('metrics_version', '1');

-- ------------------------------------------------------------------ 项目与候选
CREATE TABLE IF NOT EXISTS project (
  id          TEXT PRIMARY KEY,                 -- AC / ENG
  name        TEXT NOT NULL,
  kind        TEXT NOT NULL DEFAULT '',         -- 教育 / 内部工具
  form        TEXT NOT NULL DEFAULT '',         -- Web / 桌面 / API
  created_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

CREATE TABLE IF NOT EXISTS candidate (
  id            TEXT PRIMARY KEY,               -- C-ENG-101
  project_id    TEXT NOT NULL REFERENCES project(id),
  version       TEXT NOT NULL,
  sha256        TEXT NOT NULL,
  built_at      TEXT,
  env_json      TEXT NOT NULL DEFAULT '{}',     -- 环境指纹
  status        TEXT NOT NULL DEFAULT 'draft'
                CHECK (status IN ('draft','frozen','superseded')),
  frozen_at     TEXT,
  version_no    INTEGER NOT NULL DEFAULT 1,     -- 乐观锁
  UNIQUE (project_id, version),
  UNIQUE (sha256)
);

-- ------------------------------------------------------------------ 证据
-- blob 在文件系统：evidence/blobs/<sha2>/<sha256>；本表只存元数据
CREATE TABLE IF NOT EXISTS evidence (
  id              TEXT PRIMARY KEY,             -- EV-0112
  sha256          TEXT NOT NULL UNIQUE,
  bytes           INTEGER NOT NULL,
  mime            TEXT NOT NULL DEFAULT '',
  orig_name       TEXT NOT NULL DEFAULT '',
  origin_project  TEXT NOT NULL REFERENCES project(id),
  candidate_id    TEXT REFERENCES candidate(id),-- 允许先到后绑（需在提交时补齐）
  role            TEXT NOT NULL CHECK (role IN ('dev','wb','bb','qs','probe')),
  sensitivity     TEXT NOT NULL DEFAULT 'internal'
                  CHECK (sensitivity IN ('public','internal','sensitive','customer')),
  server_at       TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  client_at       TEXT NOT NULL DEFAULT '',
  skew_ms         INTEGER NOT NULL DEFAULT 0,
  version_no      INTEGER NOT NULL DEFAULT 1,
  orphan          INTEGER NOT NULL DEFAULT 0    -- 对账时标孤儿
);
CREATE INDEX IF NOT EXISTS idx_evidence_cand ON evidence(candidate_id);

-- ------------------------------------------------------------------ 事实（Fact Schema）
CREATE TABLE IF NOT EXISTS fact (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  candidate_id  TEXT NOT NULL REFERENCES candidate(id),
  subject       TEXT NOT NULL,                  -- cap:xxx / route:/login / api:POST /api/x
  predicate     TEXT NOT NULL,                  -- 受控词表，见契约文档
  value_type    TEXT NOT NULL CHECK (value_type IN ('bool','int','number','string','enum','json')),
  value_json    TEXT NOT NULL,                  -- 统一存 JSON 标量
  probe         TEXT NOT NULL,
  probe_version TEXT NOT NULL DEFAULT '',
  evidence_id   TEXT REFERENCES evidence(id),
  trace         TEXT NOT NULL DEFAULT '',       -- 无证据时的执行轨迹（请求ID/文件行）
  confidence    REAL NOT NULL DEFAULT 1.0 CHECK (confidence >= 0 AND confidence <= 1),
  server_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  client_at     TEXT NOT NULL DEFAULT '',
  skew_ms       INTEGER NOT NULL DEFAULT 0,
  conflict      INTEGER NOT NULL DEFAULT 0,
  UNIQUE (candidate_id, subject, predicate, server_at)
);
CREATE INDEX IF NOT EXISTS idx_fact_lookup ON fact(candidate_id, subject, predicate, server_at DESC);

-- ------------------------------------------------------------------ 缺口
CREATE TABLE IF NOT EXISTS finding (
  id            TEXT PRIMARY KEY,               -- F-0001
  project_id    TEXT NOT NULL REFERENCES project(id),
  title         TEXT NOT NULL,
  sev           TEXT NOT NULL CHECK (sev IN ('P0','P1','P2','P3')),
  stage         TEXT NOT NULL DEFAULT 'open'
                CHECK (stage IN ('open','fixing','reverify','disputed','closed','waived')),
  rule_id       TEXT NOT NULL DEFAULT '',       -- 依据规则
  clause_id     TEXT NOT NULL DEFAULT '',       -- 依据条款
  facts_json    TEXT NOT NULL DEFAULT '[]',     -- 产生该缺口的事实 id 列表
  -- 三段授权
  fact_note     TEXT NOT NULL DEFAULT '',       -- 事实区（测试方）
  fix_note      TEXT NOT NULL DEFAULT '',       -- 责任区（开发）
  verdict_note  TEXT NOT NULL DEFAULT '',       -- 裁决区（验收方）
  owner         TEXT NOT NULL DEFAULT '',
  due_at        TEXT NOT NULL DEFAULT '',
  created_at    TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  version_no    INTEGER NOT NULL DEFAULT 1      -- 乐观锁
);
CREATE INDEX IF NOT EXISTS idx_finding_sev ON finding(sev, stage);

-- 缺口 × 候选：同一缺口跨版本存在（复现矩阵）
CREATE TABLE IF NOT EXISTS finding_candidate (
  finding_id    TEXT NOT NULL REFERENCES finding(id),
  candidate_id  TEXT NOT NULL REFERENCES candidate(id),
  seen_at       TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  reproduced    INTEGER NOT NULL DEFAULT 1,     -- 该版本是否仍能复现
  PRIMARY KEY (finding_id, candidate_id)
);

-- 自然键：防探测器重跑产生重复缺口
CREATE UNIQUE INDEX IF NOT EXISTS uq_finding_natural
  ON finding(project_id, rule_id, clause_id) WHERE stage <> 'closed';

-- ------------------------------------------------------------------ 审计链（防篡改）
CREATE TABLE IF NOT EXISTS audit_event (
  seq        INTEGER PRIMARY KEY AUTOINCREMENT, -- 严格递增
  prev_hash  TEXT NOT NULL,                     -- 上一条的 hash（首条为 64 个 0）
  hash       TEXT NOT NULL,                     -- sha256(canonical(除 hash 外全部字段))
  at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  actor      TEXT NOT NULL,
  role       TEXT NOT NULL,
  action     TEXT NOT NULL,                     -- finding.opened / signature.created ...
  target     TEXT NOT NULL DEFAULT '',
  detail     TEXT NOT NULL DEFAULT '',
  server_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);
CREATE INDEX IF NOT EXISTS idx_audit_action ON audit_event(action, at);

-- 禁止改历史（应用层也拦，这里再兜一层）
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

-- ------------------------------------------------------------------ 插件宿主（子进程模型）
CREATE TABLE IF NOT EXISTS plugin_run (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  plugin        TEXT NOT NULL,
  plugin_version TEXT NOT NULL DEFAULT '',
  candidate_id  TEXT NOT NULL REFERENCES candidate(id),
  started_at    TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  ended_at      TEXT NOT NULL DEFAULT '',
  exit_code     INTEGER,
  timeout_ms    INTEGER NOT NULL DEFAULT 120000,
  memory_mb     INTEGER NOT NULL DEFAULT 512,
  facts_out     INTEGER NOT NULL DEFAULT 0,
  stderr_tail   TEXT NOT NULL DEFAULT '',
  status        TEXT NOT NULL DEFAULT 'running'
                CHECK (status IN ('running','ok','timeout','crashed','rejected'))
);

-- ------------------------------------------------------------------ 签字（含冻结窗口）
CREATE TABLE IF NOT EXISTS signature (
  id              TEXT PRIMARY KEY,             -- S-0001
  candidate_id    TEXT NOT NULL REFERENCES candidate(id),
  role            TEXT NOT NULL,
  evidence_hash   TEXT NOT NULL,                -- 证据包 manifest 哈希
  binding_hash    TEXT NOT NULL,                -- 标准绑定哈希
  audit_tail_hash TEXT NOT NULL,                -- 审计链尾哈希（签字时点）
  declared        TEXT NOT NULL,
  mode            TEXT NOT NULL DEFAULT 'single'
                  CHECK (mode IN ('single','dual')),
  at              TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  status          TEXT NOT NULL DEFAULT 'active'
                  CHECK (status IN ('active','superseded'))
);

-- 冻结窗口：签字进行中的候选，写操作必须排队
CREATE TABLE IF NOT EXISTS freeze_window (
  candidate_id  TEXT PRIMARY KEY REFERENCES candidate(id),
  opened_at     TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  closed_at     TEXT NOT NULL DEFAULT '',
  reason        TEXT NOT NULL DEFAULT 'signing'
);

-- ------------------------------------------------------------------ 备份记录
CREATE TABLE IF NOT EXISTS backup_record (
  id           TEXT PRIMARY KEY,
  at           TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  db_sha256    TEXT NOT NULL,
  blobs_sha256 TEXT NOT NULL,
  snapshot_id  TEXT NOT NULL,                   -- DB 与 blob 同一时刻快照
  method       TEXT NOT NULL DEFAULT 'online-backup'
);
