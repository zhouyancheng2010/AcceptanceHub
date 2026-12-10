-- 009_tenant.sql —— 多租户（第三层）
-- 约定：
--   * tenant 是最高层边界：project 属于 tenant，账号通过成员关系进入 tenant
--   * 缺省租户 T-DEFAULT 承载存量数据（迁移时把已有 project 归入它）
--   * 所有查询必须带 tenant 边界，越界一律 404（不是 403）
--
-- 幂等性（本脚本每次启动都会重跑，见 server/main.cpp 的 migrations 列表）：
--   * 建表 / 建索引全部 IF NOT EXISTS
--   * 迁移写入用 INSERT OR IGNORE（主键冲突即跳过，不会重复挂载、不会覆盖已有映射）
--   * api_token.tenant_id 的补列是 DDL，SQLite 的 ALTER TABLE 没有 IF NOT EXISTS，
--     也不能在纯 SQL 里按 PRAGMA table_info 做条件分支；因此该列由
--     server/api_tenant.cpp::ahtenant::ensure_schema() 在启动时用
--     PRAGMA table_info(api_token) 判断后补 ALTER（幂等，重复启动安全）。
--     本脚本只负责建表、建索引与存量数据迁移。

CREATE TABLE IF NOT EXISTS tenant (
  id          TEXT PRIMARY KEY,                 -- T-xxxx
  name        TEXT NOT NULL,
  status      TEXT NOT NULL DEFAULT 'active',   -- active|suspended|closed
  plan        TEXT NOT NULL DEFAULT 'free',     -- free|pro|enterprise（配额档位）
  created_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  created_by  TEXT NOT NULL DEFAULT ''
);

CREATE TABLE IF NOT EXISTS tenant_member (
  id          TEXT PRIMARY KEY,
  tenant_id   TEXT NOT NULL REFERENCES tenant(id),
  user_id     TEXT NOT NULL REFERENCES app_user(id),
  role        TEXT NOT NULL DEFAULT 'member',   -- owner|admin|member|observer
  created_at  TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  created_by  TEXT NOT NULL DEFAULT '',
  deleted_at  TEXT NOT NULL DEFAULT '',
  deleted_by  TEXT NOT NULL DEFAULT '',
  UNIQUE (tenant_id, user_id)
);
CREATE INDEX IF NOT EXISTS idx_tm_user ON tenant_member(user_id);
CREATE INDEX IF NOT EXISTS idx_tm_tenant ON tenant_member(tenant_id);
-- 活跃成员判定：WHERE tenant_id=? AND user_id=? AND deleted_at=''
CREATE INDEX IF NOT EXISTS idx_tm_active
  ON tenant_member(tenant_id, user_id, deleted_at);

-- 缺省租户（幂等）
INSERT OR IGNORE INTO tenant(id, name, status, plan, created_by)
VALUES ('T-DEFAULT', '默认租户', 'active', 'enterprise', 'system');

-- ------------------------------------------------------------------ 项目 ↔ 租户
-- 001 建的 project 表不允许加列（表结构冻结），因此用映射表表达归属。
-- 一个项目可以挂到多个租户（共享项目 / 联合验收），可见性取并集；
-- 未挂载的项目按 T-DEFAULT 处理（存量兼容 + 新项目默认归属，见 store.cpp::actor_from）。
CREATE TABLE IF NOT EXISTS tenant_project (
  tenant_id  TEXT NOT NULL REFERENCES tenant(id),
  project_id TEXT NOT NULL REFERENCES project(id),
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  created_by TEXT NOT NULL DEFAULT '',
  PRIMARY KEY (tenant_id, project_id)
);
CREATE INDEX IF NOT EXISTS idx_tp_project ON tenant_project(project_id);

-- 存量数据迁移：所有已存在项目归入缺省租户（幂等）
-- 只把"没有任何租户映射"的项目归入缺省租户。
-- 若无条件插入，已挂到客户租户(T-A)的项目在每次启动后也会挂上 T-DEFAULT，
-- 等于默认租户能看见所有客户项目（跨租户泄露）。
INSERT OR IGNORE INTO tenant_project(tenant_id, project_id, created_by)
SELECT 'T-DEFAULT', p.id, 'migration'
FROM project p
WHERE NOT EXISTS (SELECT 1 FROM tenant_project tp WHERE tp.project_id = p.id);
