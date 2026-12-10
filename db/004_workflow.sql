-- AcceptanceHub D1 迁移：工单 / 事件 / 交接 / 测试资料 / 复核 / API 令牌
-- 依据 docs/API契约_D1_V0.1.md §9（列名与顺序以契约为准）
-- 幂等：全部 IF NOT EXISTS；不改动 001/002/003 已有表与索引。
-- 校验策略：状态机与字段合法性在应用层强制（契约 §3/§4/§5），本文件只保证结构与边界索引。

PRAGMA foreign_keys = ON;

-- ------------------------------------------------------------------ 工单
-- 列表游标：(project_id, created_at, id) —— 禁止 offset（PERF-B14）
CREATE TABLE IF NOT EXISTS work_order (
  id                     TEXT PRIMARY KEY,                -- WO-0001
  project_id             TEXT NOT NULL REFERENCES project(id),
  title                  TEXT NOT NULL,
  severity               TEXT NOT NULL DEFAULT 'P2',      -- P0/P1/P2/P3（应用层校验）
  module                 TEXT NOT NULL DEFAULT '',
  assignee_role          TEXT NOT NULL DEFAULT 'dev',     -- dev/wb/bb/qs（应用层校验）
  status                 TEXT NOT NULL DEFAULT 'open',    -- open/acked/submitted/verified/rejected/closed
  blocking               INTEGER NOT NULL DEFAULT 0,
  reproduce_json         TEXT NOT NULL DEFAULT '[]',
  actual                 TEXT NOT NULL DEFAULT '',
  expected               TEXT NOT NULL DEFAULT '',
  acceptance_json        TEXT NOT NULL DEFAULT '[]',
  evidence_required_json TEXT NOT NULL DEFAULT '[]',
  ack_by                 TEXT NOT NULL DEFAULT '',
  ack_at                 TEXT NOT NULL DEFAULT '',
  created_at             TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);
CREATE INDEX IF NOT EXISTS idx_work_order_cursor
  ON work_order(project_id, created_at, id);
CREATE INDEX IF NOT EXISTS idx_work_order_queue
  ON work_order(project_id, assignee_role, status, created_at, id);
CREATE INDEX IF NOT EXISTS idx_work_order_ack
  ON work_order(project_id, ack_by);

-- ------------------------------------------------------------------ 工单时间线
CREATE TABLE IF NOT EXISTS order_event (
  id           TEXT PRIMARY KEY,                         -- OE-0001
  order_id     TEXT NOT NULL REFERENCES work_order(id),
  seq          INTEGER NOT NULL,
  action       TEXT NOT NULL,                            -- ack/submit/verify/reopen
  by_user      TEXT NOT NULL DEFAULT '',
  at           TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  payload_json TEXT NOT NULL DEFAULT '{}',
  UNIQUE (order_id, seq)
);
CREATE INDEX IF NOT EXISTS idx_order_event_order
  ON order_event(order_id, seq);

-- ------------------------------------------------------------------ 交接单
CREATE TABLE IF NOT EXISTS handover (
  id           TEXT PRIMARY KEY,                         -- HO-0001
  project_id   TEXT NOT NULL REFERENCES project(id),
  candidate_id TEXT NOT NULL REFERENCES candidate(id),
  sha256       TEXT NOT NULL,
  to_json      TEXT NOT NULL DEFAULT '[]',
  artifacts    TEXT NOT NULL DEFAULT '',
  env          TEXT NOT NULL DEFAULT '',
  accounts     TEXT NOT NULL DEFAULT '',
  known_issues TEXT NOT NULL DEFAULT '',
  untestable   TEXT NOT NULL DEFAULT '',
  contact      TEXT NOT NULL DEFAULT '',
  from_user    TEXT NOT NULL DEFAULT '',
  at           TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  ack_by       TEXT NOT NULL DEFAULT '',
  ack_at       TEXT NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_handover_cursor
  ON handover(project_id, at, id);
CREATE INDEX IF NOT EXISTS idx_handover_sha
  ON handover(project_id, sha256);
CREATE INDEX IF NOT EXISTS idx_handover_candidate
  ON handover(candidate_id, at);

-- ------------------------------------------------------------------ 测试用例
CREATE TABLE IF NOT EXISTS test_case (
  id           TEXT PRIMARY KEY,                         -- TC-ENG-0001
  project_id   TEXT NOT NULL REFERENCES project(id),
  name         TEXT NOT NULL,
  target       TEXT NOT NULL DEFAULT '',
  type         TEXT NOT NULL DEFAULT '',
  steps        TEXT NOT NULL DEFAULT '',
  expect       TEXT NOT NULL DEFAULT '',
  candidate_id TEXT REFERENCES candidate(id),
  at           TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);
CREATE INDEX IF NOT EXISTS idx_test_case_cursor
  ON test_case(project_id, at, id);
CREATE INDEX IF NOT EXISTS idx_test_case_target
  ON test_case(project_id, target);

-- ------------------------------------------------------------------ 测试环境
CREATE TABLE IF NOT EXISTS test_env (
  id         TEXT PRIMARY KEY,                           -- ENV-0001
  project_id TEXT NOT NULL REFERENCES project(id),
  name       TEXT NOT NULL,
  os         TEXT NOT NULL DEFAULT '',
  browser    TEXT NOT NULL DEFAULT '',
  build      TEXT NOT NULL DEFAULT '',
  account    TEXT NOT NULL DEFAULT '',
  at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);
CREATE INDEX IF NOT EXISTS idx_test_env_cursor
  ON test_env(project_id, at, id);

-- ------------------------------------------------------------------ 测试执行
CREATE TABLE IF NOT EXISTS test_run (
  id                TEXT PRIMARY KEY,                    -- RUN-0001
  project_id        TEXT NOT NULL REFERENCES project(id),
  candidate_id      TEXT REFERENCES candidate(id),
  executor          TEXT NOT NULL DEFAULT '',
  env               TEXT NOT NULL DEFAULT '',
  case_ids_json     TEXT NOT NULL DEFAULT '[]',
  evidence_ids_json TEXT NOT NULL DEFAULT '[]',
  passed            INTEGER NOT NULL DEFAULT 0,
  failed            INTEGER NOT NULL DEFAULT 0,
  blocked           INTEGER NOT NULL DEFAULT 0,
  note              TEXT NOT NULL DEFAULT '',
  at                TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);
CREATE INDEX IF NOT EXISTS idx_test_run_cursor
  ON test_run(project_id, at, id);
CREATE INDEX IF NOT EXISTS idx_test_run_candidate
  ON test_run(candidate_id, at);

-- ------------------------------------------------------------------ 复核记录
CREATE TABLE IF NOT EXISTS review_record (
  id         TEXT PRIMARY KEY,                           -- RV-0001
  project_id TEXT NOT NULL REFERENCES project(id),
  subject    TEXT NOT NULL DEFAULT '',
  author     TEXT NOT NULL DEFAULT '',
  reviewer   TEXT NOT NULL DEFAULT '',
  method     TEXT NOT NULL DEFAULT '',
  evidence   TEXT NOT NULL DEFAULT '',
  verdict    TEXT NOT NULL DEFAULT '',                   -- 一致/不一致/无法判定（应用层校验）
  at         TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);
CREATE INDEX IF NOT EXISTS idx_review_cursor
  ON review_record(project_id, at, id);
CREATE INDEX IF NOT EXISTS idx_review_subject
  ON review_record(subject, at, id);

-- ------------------------------------------------------------------ API 令牌
-- 只存 token 的 sha256，不存原文；撤销 = revoked_at 非空。
CREATE TABLE IF NOT EXISTS api_token (
  id               TEXT PRIMARY KEY,                     -- TK-xxxxxxxxxxxx
  user_id          TEXT NOT NULL REFERENCES app_user(id),
  project_ids_json TEXT NOT NULL DEFAULT '[]',
  role             TEXT NOT NULL,
  token_hash       TEXT NOT NULL UNIQUE,
  expires_at       TEXT NOT NULL DEFAULT '',
  revoked_at       TEXT NOT NULL DEFAULT ''
);
CREATE INDEX IF NOT EXISTS idx_api_token_user
  ON api_token(user_id, revoked_at);
CREATE INDEX IF NOT EXISTS idx_api_token_expiry
  ON api_token(expires_at);
