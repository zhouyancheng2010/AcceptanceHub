-- 011_ops.sql —— 运维面（备份记录 / 自检）（第三层）
-- 依据：docs/运维手册_V1.0.md；接口实现见 server/api_ops.cpp
--
-- 约定：
--   * backup_record 是「备份事实」的唯一登记处：一行 = 一个已落盘、并经服务端
--     SHA256 复算的文件；没有登记的文件不算备份；
--   * path 只存相对路径（artifacts/backups/...），禁止绝对路径（标准 §13 / PATH-001..006）；
--   * id 形态：BK-yyyymmdd-HHMMSS（UTC，秒级）；同秒冲突由服务端顺延一秒；
--   * 审计动作：ops.backup（target = 备份 id，detail = 文件相对路径/大小/SHA256/结构版本）；
--   * schema_version 记录「备份时的结构基线」：011_ops#<结构指纹 8 位>，
--     用于事后判断「这份备份是哪个结构下打的」，不是业务版本号。
--
-- 幂等性（重要，与 007_signature 同一套做法）：
--   001_core.sql 第 188 行已经建过一张**列集合不同**的旧 backup_record
--   （id/at/db_sha256/blobs_sha256/snapshot_id/method）。SQLite 的
--   CREATE TABLE IF NOT EXISTS 在建表后不会补列，也**没有**条件 DDL /
--   ADD COLUMN IF NOT EXISTS；本脚本每次启动都会重跑，因此这里只声明「目标结构」，
--   已有库的列对齐与索引建立放在 server/api_ops.cpp 的 ensure_schema()，
--   在 mount_ops() 时做一次幂等对齐：
--     a) 旧表且 0 行 → 重命名为 backup_record_legacy_001，再按本文件结构重建；
--     b) 旧表有数据   → 逐列 ALTER TABLE ADD COLUMN 补齐（不丢旧行）；
--     c) 最后建索引。
--
--   索引**不能**写在本文件：旧库上没有 created_at 列，直接执行会
--   "no such column: created_at" 并让整个服务启动失败（migrate 出错即退出）。
--   目标索引（等价 DDL，由 api_ops.cpp ensure_schema() 在列对齐后执行）：
--     CREATE INDEX IF NOT EXISTS idx_bk_time ON backup_record(created_at);

CREATE TABLE IF NOT EXISTS backup_record (
  id TEXT PRIMARY KEY,                 -- BK-yyyymmdd-HHMMSS
  kind TEXT NOT NULL,                  -- full|incremental
  path TEXT NOT NULL,
  size_bytes INTEGER NOT NULL,
  sha256 TEXT NOT NULL,
  schema_version TEXT NOT NULL DEFAULT '',
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
  created_by TEXT NOT NULL DEFAULT '',
  note TEXT NOT NULL DEFAULT ''
);
