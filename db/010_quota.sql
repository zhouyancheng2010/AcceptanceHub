-- 010_quota.sql —— 配额与用量（第三层）
--
-- 目的：AcceptanceHub 对外提供给第三方时，必须能限制单个租户占用的资源，
--       避免一个客户跑满整台机器。这里只存「限额」；「用量」不建明细表，
--       由服务端实时聚合（数据量小，且 003 已为相关表建了索引）。
--
-- 口径（与 server/api_quota.cpp 一一对应）：
--   project       当前租户下 project 数
--   order         这些项目的 work_order 数
--   evidence_mb   这些项目 evidence.bytes 之和 / 1048576
--   run           这些项目的 test_run 数
--   signature     这些项目（经 candidate 关联）的 signature 数
--   api_calls_day 今天（UTC 自然日）audit_event 中 action='api.request' 且
--                 actor 属于该租户的条数
--
-- 约定：
--   * limit_value = -1 表示不限；
--   * 缺省租户 T-DEFAULT 承载存量数据（见 009_tenant.sql），因此 T-DEFAULT 的
--     project 口径为「全部项目」，其它租户按 project_member ∩ tenant_member 归属；
--   * 未单独配置限额的租户回落到 T-DEFAULT 的 free 档限额（在 api_quota.cpp 实现）；
--   * 幂等：可重复执行，不覆盖管理员已改过的限额。
--
-- 依据：AGENTS.md 硬规则（禁止绝对路径）、docs/企业级开发标准_V1.0.0.md §2 功能/UI、
--       §5 测试验收。

PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS quota (
  tenant_id   TEXT NOT NULL REFERENCES tenant(id),
  metric      TEXT NOT NULL,            -- project|order|evidence_mb|run|signature|api_calls_day
  limit_value INTEGER NOT NULL,         -- -1 表示不限
  updated_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  updated_by  TEXT NOT NULL DEFAULT '',
  PRIMARY KEY (tenant_id, metric)
);

-- 缺省配额（幂等）：free 档
-- INSERT OR IGNORE 保证重跑迁移不会把管理员调过的限额冲回默认值。
INSERT OR IGNORE INTO quota(tenant_id, metric, limit_value) VALUES
  ('T-DEFAULT', 'project', 10),
  ('T-DEFAULT', 'order', 200),
  ('T-DEFAULT', 'evidence_mb', 2048),
  ('T-DEFAULT', 'run', 500),
  ('T-DEFAULT', 'signature', 100),
  ('T-DEFAULT', 'api_calls_day', 20000);
