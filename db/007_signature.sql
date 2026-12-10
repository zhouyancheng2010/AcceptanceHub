-- 007_signature.sql —— 签字与放行结论（白盒 WB-05）
--
-- 问题：签字页的「可放行」结论原先只存在浏览器 localStorage（prefs.evidenceRate
--       + mock kpi），改一个前端数字就能签字通过，服务端没有任何记录。
-- 目标：签字与「可放行结论」全部落库，且结论由服务端重算，不信任前端传值。
--
-- 范围：只新增/补齐 signature 表与索引；不改 001/002/003/004/005/006 已有表。
-- 幂等：表用 IF NOT EXISTS；列与索引的补齐见下方说明。
--
-- ---------------------------------------------------------------------------
-- 与 001_core.sql 的关系（重要）
-- ---------------------------------------------------------------------------
-- 001_core.sql 第 163-177 行已经建过一张旧的 signature 表（id/candidate_id/role/
-- evidence_hash/binding_hash/audit_tail_hash/declared/mode/at/status），列集合与
-- WB-05 需要的结论列不同。SQLite 的 CREATE TABLE IF NOT EXISTS 在建表后不会补列，
-- 且 SQLite **没有** 条件 DDL / ADD COLUMN IF NOT EXISTS，本文件若直接对
-- project_id / signed_at 建索引，在已有库（001 已建旧表）上执行会报
-- "no such column" 并让服务启动失败。
--
-- 因此分工如下（唯一实现点，避免两份真相）：
--   1) 本文件：定义签字表的**目标结构**（新库直接可用；已有库上是幂等空操作）。
--   2) server/api_signature.cpp 的 ensure_schema()：启动挂载路由时对已有库做一次
--      幂等对齐——
--        a. 旧表（缺 basis_json）且 0 行 → 重命名为 signature_legacy_001，再按本文件
--           结构建新表（旧表没有任何写入方，重命名只为留痕，不丢数据）；
--        b. 旧表有数据 → 逐列 ALTER TABLE ADD COLUMN 补齐本文件的新列（不丢旧行）；
--        c. 建索引（本文件下方注释里给出与代码完全一致的 DDL）：
--             CREATE INDEX IF NOT EXISTS idx_sig_project
--               ON signature(project_id, signed_at);
--             CREATE INDEX IF NOT EXISTS idx_sig_candidate
--               ON signature(candidate_id);
--             CREATE UNIQUE INDEX IF NOT EXISTS uq_sig_candidate
--               ON signature(candidate_id);   -- 同一候选只允许一条签字（重复签字 409）
--
-- 说明：索引故意放在 ensure_schema() 而不是本文件，是因为它们引用的 project_id /
--       signed_at 只在对齐之后才存在；放在这里会让已有库的启动迁移失败。
--
-- 结论口径（与 GET /api/v1/signatures/precheck 一一对应）：
--   1. candidate.status = 'frozen'
--   2. 项目未闭环 P0 工单数 = 0（severity='P0' 且 status 不在 verified/closed）
--   3. 项目已 submit 但未 verified 的工单数 = 0（status='submitted'）
--   4. 候选证据数 > 0，且每条 submit 引用的 evidence_sha 都能在同一候选的 evidence 里查到
--   5. 签字人 ≠ 复核人（该候选的 review_record.author 不能是当前签字人）
-- 任一条不满足 → POST /api/v1/signatures 返回 422 ACC-422-009，fixes 逐条给出实际值。

PRAGMA foreign_keys = ON;

-- ------------------------------------------------------------------ 签字（放行结论）
-- basis_json 是**计算当时的快照**：各计数、阈值、候选 sha、时间、签字人。
-- 半年后回查「当时为什么放行」时，只能信这份快照，不能重新计算（数据会变）。
CREATE TABLE IF NOT EXISTS signature (
  id              TEXT PRIMARY KEY,               -- SIG-xxxxxxxx
  project_id      TEXT NOT NULL REFERENCES project(id),
  candidate_id    TEXT NOT NULL REFERENCES candidate(id),
  kind            TEXT NOT NULL DEFAULT 'accept', -- accept|reject
  verdict         TEXT NOT NULL DEFAULT 'pass',   -- pass|fail
  basis_json      TEXT NOT NULL DEFAULT '{}',     -- 服务端算出的依据快照
  signer_user_id  TEXT NOT NULL,                  -- app_user.id（签字人）
  signer_role     TEXT NOT NULL,                  -- 签字人当时的角色
  note            TEXT NOT NULL DEFAULT '',       -- 签字声明/意见
  signed_at       TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))
);

-- 索引（实际 DDL 见 api_signature.cpp ensure_schema()，原因见文件头）：
--   idx_sig_project   ON signature(project_id, signed_at)  —— 按项目取历史签字
--   idx_sig_candidate ON signature(candidate_id)           —— 判重 / 反查
--   uq_sig_candidate  ON signature(candidate_id) UNIQUE    —— 数据层兜住重复签字

-- 文件结束：本迁移不改 001 的 project/candidate/evidence/work_order，也不改
--            004 的 review_record；签字结论的准入计算只读它们。
