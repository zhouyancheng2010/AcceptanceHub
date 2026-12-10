-- AcceptanceHub D2 迁移：项目成员（项目授权）
-- 依据：docs/D2待办_V0.1.md D2-02（新账号注册后必须被管理员授权才能看到项目）
--       docs/API契约_D1_V0.1.md §10 不变量 1（越权一律 404，避免项目探测）
-- 范围：只新建 project_member 表与索引；不改动 001/002/003/004 已有表、列与索引。
-- 幂等：全部 IF NOT EXISTS；可重复执行。
-- 删除语义：软删除（deleted_at / deleted_by 非空即视为已移除），不做物理删除，
--           与 D2-08「删除/作废语义」一致；重新授权时复用同一行（解除软删除）。
-- 校验：role 的取值（owner|member|observer）在应用层强制，避免改表结构时迁移困难。

PRAGMA foreign_keys = ON;

-- ------------------------------------------------------------------ 项目成员
-- UNIQUE(project_id, user_id)：一个用户在一个项目内只有一条授权记录；
--   移除后再授权走 UPDATE 复活，因此删除不能是物理删除，否则审计无法追溯。
CREATE TABLE IF NOT EXISTS project_member (
  id         TEXT PRIMARY KEY,                       -- PM-xxxxxxxxxxxx
  project_id TEXT NOT NULL REFERENCES project(id),
  user_id    TEXT NOT NULL REFERENCES app_user(id),
  role       TEXT NOT NULL DEFAULT 'member',         -- owner|member|observer（应用层校验）
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  created_by TEXT NOT NULL DEFAULT '',
  deleted_at TEXT NOT NULL DEFAULT '',               -- 非空 = 已移除（软删除）
  deleted_by TEXT NOT NULL DEFAULT '',
  UNIQUE(project_id, user_id)
);

-- 反查「某用户被授权了哪些项目」（GET /api/v1/projects 的主查询）
CREATE INDEX IF NOT EXISTS idx_pm_user ON project_member(user_id);

-- 反查「某项目有哪些成员」（GET /api/v1/projects/{id}/members 的主查询）
CREATE INDEX IF NOT EXISTS idx_pm_project ON project_member(project_id);

-- 活跃成员判定：WHERE project_id=? AND user_id=? AND deleted_at=''
-- 部分索引只收未移除的行，体积极小，避免每次鉴权都回表扫软删除行。
CREATE INDEX IF NOT EXISTS idx_pm_active
  ON project_member(project_id, user_id, deleted_at);

-- 文件结束：本迁移不改 001 的 project/candidate，也不给已有表加列。
