-- =============================================================================
-- AcceptanceHub 性能索引与分区建议 v0.1
-- 文件：db/003_perf_index.sql
-- 状态：建议稿 —— 不自动执行、不修改已有表、不改数据
-- 依据：db/001_core.sql（表结构）、db/002_auth.sql（会话/登录）
--       docs/架构_百万级容量设计_V0.1.md §3（写读模型）、§8.3（NAS 上可做的 8 件事）
-- 方言：SQLite 3.35+ 为主线；PostgreSQL 等价写法在每条注释中给出
-- 目标：PERF-B13（单表 100 万行 P95 ≤ 300ms）、PERF-B14（keyset 不扫全表）
--       PERF-B25（慢查询可定位的前提：查询必须走索引，否则慢日志只记录不解决）
--
-- 执行纪律（重要）：
--   1) 大表建索引会持有写锁。SQLite 无 online DDL，必须在维护窗口执行；
--      PostgreSQL 用 CREATE INDEX CONCURRENTLY（见每条注释）。
--   2) 执行前先跑 §0 的 EXPLAIN QUERY PLAN，确认"现在确实没走索引"。
--   3) 上线后 30 天复核：pg_stat_user_indexes.idx_scan = 0 的索引一律删除；
--      SQLite 用 EXPLAIN QUERY PLAN 抽查，未被任何查询命中的索引同样删除。
--   4) 写热点表新增索引设上限：fact ≤ 2、login_event ≤ 1、audit_event ≤ 3
--      （审计表读写都重，3 已是上限）。每个索引都是一次写放大。
--   5) 本文件只 CREATE INDEX；不改列、不建表、不删索引。
--      需要"替换"现有索引时，只给建议，由维护窗口另行执行。
-- =============================================================================


-- =============================================================================
-- §0 现状核对（执行前先看，确认没有重复索引）
-- 001_core.sql / 002_auth.sql 已存在：
--   idx_evidence_cand        evidence(candidate_id)
--   idx_fact_lookup          fact(candidate_id, subject, predicate, server_at DESC)
--   idx_finding_sev          finding(sev, stage)
--   uq_finding_natural       finding(project_id, rule_id, clause_id) WHERE stage <> 'closed'
--   idx_audit_action         audit_event(action, at)
--   idx_session_user         session(user_id, expires_at)
--   idx_login_event_at       login_event(at)
--   uq_user_username         app_user(lower(username))
--   UNIQUE(candidate.project_id, version) / UNIQUE(candidate.sha256)
--   UNIQUE(evidence.sha256) / UNIQUE(fact: candidate_id, subject, predicate, server_at)
--   PK: finding(finding_id, candidate_id)
--
-- 说明：uq_finding_natural 是"防重复缺口"的**部分唯一索引**，不是列表查询索引；
--       它按 (project_id, rule_id, clause_id) 定位，不能替代按 stage/时间排序的列表查询。
-- =============================================================================


-- =============================================================================
-- §1 finding：缺口列表（最高频查询，P95 目标 ≤ 300ms）
-- =============================================================================

-- Q: GET /projects/{p}/findings?stage=open&cursor=...
--    WHERE project_id=? AND stage=? ORDER BY created_at DESC, id DESC LIMIT 51
-- 顺序理由：
--   project_id、stage 都是等值条件 → 放最左（左前缀可独立用于 project_id 列表）；
--   created_at 决定排序 → 紧随等值列，索引内已有序，取 51 行即停，无 filesort；
--   id 作唯一 tiebreaker（同一毫秒可能多条），保证游标不重复、不丢行。
-- 代价：finding 是低频更新表，可接受 1 个宽索引。
-- PG: CREATE INDEX CONCURRENTLY idx_finding_proj_stage_ct ON finding(project_id, stage, created_at DESC, id DESC);
CREATE INDEX IF NOT EXISTS idx_finding_proj_stage_ct
  ON finding(project_id, stage, created_at, id);

-- Q: GET /projects/{p}/findings?sev=P0&cursor=...
--    WHERE project_id=? AND sev=? ORDER BY created_at DESC, id DESC LIMIT 51
-- 顺序理由：同 §1 第一条；sev 基数低（4 值），单独 (sev, stage) 已有
--   idx_finding_sev 覆盖全局看板；本索引服务"项目内按严重度"。
-- 注意：不要为 (project_id, sev, stage, created_at) 再建一个——三列等值时
--   stage 在中间会打断 created_at 有序性；两个索引覆盖两个真实入口更划算。
CREATE INDEX IF NOT EXISTS idx_finding_proj_sev_ct
  ON finding(project_id, sev, created_at, id);

-- Q: 我的待办 GET /findings?owner=me&stage=open
--    WHERE owner=? AND stage IN ('open','fixing') ORDER BY due_at ASC
-- 顺序理由：owner 等值在前；stage 用 IN（两值）放中；due_at 排序在后。
--   取舍：IN 会让后续列无法全局有序，PG 走 Bitmap + Sort，SQLite 可能
--   对每个 stage 分别有序再归并——两条分支各 ≤ 数百行，排序成本可忽略。
--   若要绝对避免 Sort，可拆成 (owner, stage, due_at) 的两个部分索引。
CREATE INDEX IF NOT EXISTS idx_finding_owner_stage_due
  ON finding(owner, stage, due_at);

-- Q: 逾期看板 / 催办：WHERE due_at < ? AND stage IN ('open','fixing')
-- 部分索引只收未关闭的缺口，体积通常 < 全表 10%。
CREATE INDEX IF NOT EXISTS idx_finding_open_due
  ON finding(due_at) WHERE stage IN ('open','fixing');

-- Q: 按条款反查缺口（标准升版 diff、覆盖矩阵）
--    WHERE clause_id=? AND stage <> 'closed' ORDER BY project_id
-- 顺序理由：clause_id 等值先定位；project_id 用于按项目分组/排序。
-- 部分条件与 uq_finding_natural 一致，排除已关闭的噪音。
CREATE INDEX IF NOT EXISTS idx_finding_clause_open
  ON finding(clause_id, project_id) WHERE stage <> 'closed';


-- =============================================================================
-- §2 finding_candidate：缺口 × 候选（复现矩阵）
-- =============================================================================

-- 主键 (finding_id, candidate_id) 已支持"缺口 → 哪些候选复现"。
-- Q: 反向 "候选 → 命中哪些缺口"：WHERE candidate_id=? ORDER BY seen_at DESC
-- 顺序理由：candidate_id 等值在前；seen_at 排序；finding_id 作 tiebreaker
--   且可从索引直接取到（覆盖索引，不回表）。
CREATE INDEX IF NOT EXISTS idx_fc_candidate_seen
  ON finding_candidate(candidate_id, seen_at, finding_id);


-- =============================================================================
-- §3 evidence：证据元数据（blob 在文件系统，见设计 §6）
-- =============================================================================

-- Q: 候选详情页证据时间线：WHERE candidate_id=? ORDER BY server_at DESC
-- 顺序理由：candidate_id 等值 + server_at 排序 + 主键回表取 sha256/bytes。
-- 说明：本索引**取代**现有 idx_evidence_cand(candidate_id) 单列索引；
--   单列索引是本索引的最左前缀，功能重复。建议维护窗口 DROP idx_evidence_cand
--   （本文件不写 DROP，避免误删；由变更单执行）。
CREATE INDEX IF NOT EXISTS idx_evidence_cand_server
  ON evidence(candidate_id, server_at, id);

-- Q: 项目证据页 / 导出：WHERE origin_project=? ORDER BY server_at DESC
CREATE INDEX IF NOT EXISTS idx_evidence_proj_server
  ON evidence(origin_project, server_at, id);

-- Q: 对账任务（每日）：WHERE orphan=1
-- 部分索引几乎为空，扫描成本 ≈ O(孤儿数)，不随全表增长。
CREATE INDEX IF NOT EXISTS idx_evidence_orphan
  ON evidence(orphan) WHERE orphan = 1;

-- Q: 候选冻结时的完整性校验：WHERE candidate_id=? AND role IN ('wb','bb')
-- 顺序理由：candidate_id 高选择在前，role 低基数在后；只为"按角色取证据"服务。
-- 注意：若 candidate 维度已用 idx_evidence_cand_server，本条可作为可选。
--   默认不建——避免同一前缀下建两个索引。保留为注释示例。
-- CREATE INDEX IF NOT EXISTS idx_evidence_cand_role
--   ON evidence(candidate_id, role, server_at);


-- =============================================================================
-- §4 fact：事实表（写热点，只加 2 个索引）
-- =============================================================================
-- 现有 idx_fact_lookup(candidate_id, subject, predicate, server_at DESC)
-- 已覆盖主查询：WHERE candidate_id=? AND subject=? AND predicate=?
-- 以及 ORDER BY server_at DESC。不要重复建。

-- Q: 证据 → 事实反查（"这条截图支撑了哪些事实"，签字/复核必用）
-- 顺序理由：evidence_id 等值；WHERE evidence_id IS NOT NULL 排除无证据事实
--   （fact 允许无证据但必须有 trace），部分索引体积显著更小。
CREATE INDEX IF NOT EXISTS idx_fact_evidence
  ON fact(evidence_id) WHERE evidence_id IS NOT NULL;

-- Q: 跨候选同主题对比（同一 subject 在多个候选的历史值、趋势）
--    WHERE subject=? AND predicate=? ORDER BY server_at DESC
-- 顺序理由：subject + predicate 等值（谓词受控词表，选择性高）；
--   server_at 排序；不带 candidate_id，服务"纵向对比"类报表。
-- 代价：fact 是只增表，写放大 1 次；可接受。
CREATE INDEX IF NOT EXISTS idx_fact_subject_time
  ON fact(subject, predicate, server_at);

-- Q: 插件质量统计：WHERE probe=? ORDER BY server_at DESC
-- 顺序理由：probe 等值 + 时间排序；用于"某个探测器最近产出/失败率"。
-- 与 idx_fact_subject_time 二选一时，优先保留本索引（插件治理是长期需求）。
-- 默认不建，按需开启：
-- CREATE INDEX IF NOT EXISTS idx_fact_probe_time
--   ON fact(probe, server_at);


-- =============================================================================
-- §5 audit_event：审计链（只增、不可改删，触发器兜底）
-- =============================================================================

-- Q: 审计浏览：WHERE at BETWEEN ? AND ? ORDER BY at DESC
-- 为什么不能只靠 PK(seq)：seq 是**插入顺序**，at 是**发生时间**；
--   补录、时钟回拨、批量导入会让两者不一致。按时间筛选必须有 at 索引。
CREATE INDEX IF NOT EXISTS idx_audit_at
  ON audit_event(at);

-- Q: 谁做了什么：WHERE actor=? ORDER BY at DESC
CREATE INDEX IF NOT EXISTS idx_audit_actor_at
  ON audit_event(actor, at);

-- Q: 对象历史时间线：WHERE target=? ORDER BY seq
-- target 默认空串，部分索引排除空值，体积小。
-- 顺序理由：target 等值 + seq 顺序（链上顺序即时间顺序）。
CREATE INDEX IF NOT EXISTS idx_audit_target_seq
  ON audit_event(target, seq) WHERE target <> '';

-- Q: 链校验按段/按时间切片（XL 分段链，见设计 §3.4）
-- 段键若落在 detail JSON 内，建议 CP2 迁 PG 时提升为独立列 segment_id；
-- 在此之前，按 seq 范围切片已足够（PK 有序扫描）。
-- CREATE INDEX IF NOT EXISTS idx_audit_segment
--   ON audit_event(segment_id, seq);


-- =============================================================================
-- §6 plugin_run：体检任务（每次体检 1 行，stderr_tail 可能很大）
-- =============================================================================

-- Q: 候选的体检历史：WHERE candidate_id=? ORDER BY started_at DESC
CREATE INDEX IF NOT EXISTS idx_plugin_cand_started
  ON plugin_run(candidate_id, started_at, id);

-- Q: 超时清扫任务（每分钟）：WHERE status='running' AND started_at < now - timeout
-- 部分索引只含 running 行（通常 < 100 行），清扫不扫全表。
CREATE INDEX IF NOT EXISTS idx_plugin_running
  ON plugin_run(status, started_at) WHERE status = 'running';


-- =============================================================================
-- §7 signature / freeze_window：签字与冻结（强一致，读主库）
-- =============================================================================

-- Q: 候选签字历史：WHERE candidate_id=? ORDER BY at DESC
CREATE INDEX IF NOT EXISTS idx_signature_cand_at
  ON signature(candidate_id, at);

-- Q: 门禁校验"当前是否已签字"：WHERE candidate_id=? AND status='active'
-- 部分索引保证每候选活跃签字 ≤ 1 条时，查询 O(1)。
CREATE INDEX IF NOT EXISTS idx_signature_active
  ON signature(candidate_id) WHERE status = 'active';

-- Q: 是否有进行中的冻结窗口：WHERE candidate_id=? AND closed_at=''
-- 主键已按 candidate_id 唯一，本索引为"列出所有未关闭窗口"（运维看板）服务。
CREATE INDEX IF NOT EXISTS idx_freeze_open
  ON freeze_window(candidate_id) WHERE closed_at = '';


-- =============================================================================
-- §8 session / app_user / invite_code：会话与账号（设计 §7）
-- =============================================================================

-- Q: 过期会话清理（每小时）：WHERE expires_at < now
-- 说明：撤销行也要清理，因此不做 revoked_at 过滤的全量索引更通用。
--   清理用 DELETE ... WHERE expires_at < ? LIMIT 500 循环，避免长事务。
CREATE INDEX IF NOT EXISTS idx_session_expires
  ON session(expires_at);

-- Q: 管理端按角色筛选：WHERE role=? AND status=?
-- 顺序理由：role 基数 6、status 基数 2；role 在前可缩小到单角色。
--   app_user 是小表（万级），本索引为管理端列表服务，非必须但便宜。
CREATE INDEX IF NOT EXISTS idx_user_role_status
  ON app_user(role, status);

-- Q: 锁定到期扫描（每分钟）：WHERE locked_until <> ''
-- 部分索引只收被锁账号，通常 < 100 行。
CREATE INDEX IF NOT EXISTS idx_user_locked
  ON app_user(locked_until) WHERE locked_until <> '';

-- Q: 过期邀请码清理：WHERE used_by IS NULL AND expires_at < now
CREATE INDEX IF NOT EXISTS idx_invite_expires
  ON invite_code(expires_at) WHERE used_by IS NULL;


-- =============================================================================
-- §9 candidate / login_event：候选列表与登录审计
-- =============================================================================

-- Q: GET /projects/{p}/candidates?status=...
-- 顺序理由：project_id 等值 + status 等值 + built_at 排序。
--   现有 UNIQUE(project_id, version) 不能服务按时间排序。
CREATE INDEX IF NOT EXISTS idx_candidate_proj_status
  ON candidate(project_id, status, built_at, id);

-- Q: 暴力破解检测：WHERE username=? AND at > now - 15min
-- 顺序理由：username 等值 + at 范围；现有 idx_login_event_at 只服务全局时间范围，
--   无法按账号收敛。低选择性列（result）不加，避免索引膨胀。
CREATE INDEX IF NOT EXISTS idx_login_user_at
  ON login_event(username, at);


-- =============================================================================
-- §10 明确**不建**的索引及理由（防止后来者"顺手加一个"）
-- =============================================================================
-- 1) finding(title)                    —— LIKE '%关键词%' 用不上 B-tree，需 FTS5。
-- 2) fact(value_json)                  —— JSON 标量无范围语义；查询走 subject/predicate。
-- 3) evidence(mime) / evidence(role)   —— 低选择性单列，全表 30%+ 命中不如顺序扫。
-- 4) finding(created_at) 单列          —— 被 (project_id, stage, created_at) 左前缀部分覆盖；
--                                          若确有"全站最新缺口"流，再单独评估。
-- 5) audit_event(hash)                 —— 审计表禁止 UPDATE/DELETE，hash 不用于查询；
--                                          且加 UNIQUE 会在极小概率哈希碰撞时阻断写入。
-- 6) finding(facts_json) / finding.sev_note 等文本列 —— 无等值查询场景。
-- 7) session(token_hash)               —— 已有 UNIQUE，重复。
-- 8) plugin_run(stderr_tail)           —— 大文本，任何索引都是灾难。
--
-- 索引预算：单表索引数 ≤ 5；写热点表（fact/audit_event/login_event）本次各 ≤ 2。
-- 上线 30 天后用 pg_stat_user_indexes.idx_scan / EXPLAIN 复核，
-- 未被命中的索引删除——保留无用索引 = 持续为写付费。


-- =============================================================================
-- §11 验收查询（注释形式，人工执行；只读，不改数据）
-- =============================================================================
-- ① 缺口列表必须走索引、且不出现 "USE TEMP B-TREE FOR ORDER BY"：
--    EXPLAIN QUERY PLAN
--    SELECT id, title, sev, stage, owner, created_at
--    FROM finding
--    WHERE project_id = 'ENG' AND stage = 'open'
--    ORDER BY created_at DESC, id DESC
--    LIMIT 51;
--
-- ② 游标翻页与首页耗时对比（PERF-B14）：
--    EXPLAIN QUERY PLAN
--    SELECT id FROM finding
--    WHERE project_id = 'ENG' AND stage = 'open'
--      AND (created_at, id) < ('2026-12-01T00:00:00.000Z', 'F-000900')
--    ORDER BY created_at DESC, id DESC
--    LIMIT 51;
--
-- ③ 审计按时间范围必须命中 idx_audit_at：
--    EXPLAIN QUERY PLAN
--    SELECT seq, action, at FROM audit_event
--    WHERE at >= '2026-12-01' AND at < '2027-01-01'
--    ORDER BY at DESC LIMIT 100;
--
-- ④ 100 万行实测（PERF-B13）：造数后用上述语句测 100 次取 P95，
--    目标 ≤ 300ms；同时确认 rows 扫描数 ≈ 51，而非 1000000。
--
-- ⑤ PostgreSQL 侧：
--    SELECT relname, indexrelname, idx_scan
--    FROM pg_stat_user_indexes ORDER BY idx_scan ASC;
--    30 天内 idx_scan = 0 的索引进入待删除清单。


-- =============================================================================
-- §12 分区与归档建议（仅注释，不在本文件执行）
-- =============================================================================
-- 背景：
--   · SQLite 不支持表分区；PG 10+ 支持声明式分区。
--   · audit_event 上有 trg_audit_no_update / trg_audit_no_delete 触发器，
--     **DELETE 会被 ABORT** —— 所以审计表不能"原地删旧数据"，
--     只能分区 detach（PG）或复制到独立归档库（SQLite）。
--   · 任何归档都必须保留链证据：段边界哈希 + 条数 + 首尾 seq。
--
-- 12.1 PostgreSQL 分区草案（CP2 迁移后执行，逐条评审）
-- ---------------------------------------------------------------------------
-- -- 审计：按月 RANGE 分区（"at" 是 ISO8601 文本；迁 PG 时建议改 timestamptz）
-- CREATE TABLE audit_event (
--   seq        BIGINT GENERATED ALWAYS AS IDENTITY,
--   prev_hash  TEXT NOT NULL,
--   hash       TEXT NOT NULL,
--   at         TIMESTAMPTZ NOT NULL DEFAULT now(),
--   actor      TEXT NOT NULL,
--   role       TEXT NOT NULL,
--   action     TEXT NOT NULL,
--   target     TEXT NOT NULL DEFAULT '',
--   detail     TEXT NOT NULL DEFAULT '',
--   server_at  TIMESTAMPTZ NOT NULL DEFAULT now()
-- ) PARTITION BY RANGE (at);
--
-- CREATE TABLE audit_event_2026_12 PARTITION OF audit_event
--   FOR VALUES FROM ('2026-12-01') TO ('2027-01-01');
-- -- 每月预建下月分区（cron：每月 25 日建下月，避免写入时无分区可用）
--
-- -- 归档 = detach + 转只读归档库；不要 DELETE
-- ALTER TABLE audit_event DETACH PARTITION audit_event_2024_01;
-- -- 归档前记录：SELECT count(*), min(seq), max(seq), max(hash) FROM audit_event_2024_01;
--
-- -- 事实：按 server_at 月分区；更老的分区转只读表空间（冷盘）
-- CREATE TABLE fact (...) PARTITION BY RANGE (server_at);
--
-- -- 登录事件：按月分区，保留 12 个月
-- CREATE TABLE login_event (...) PARTITION BY RANGE (at);
--
-- -- 插件运行：按月分区，保留 6 个月；stderr_tail 入库前截断到 4KB
-- CREATE TABLE plugin_run (...) PARTITION BY RANGE (started_at);
--
-- 12.2 SQLite 归档方案（当前 NAS 部署）
-- ---------------------------------------------------------------------------
-- ① 审计不能 DELETE（触发器阻断），改为"归档库文件"：
--      ATTACH DATABASE 'evidence/archive/audit_2024.db' AS arch;
--      CREATE TABLE IF NOT EXISTS arch.audit_event AS
--        SELECT * FROM main.audit_event WHERE at < '2025-01-01';
--      -- 记录段边界：条数、min(seq)、max(seq)、max(hash) 写入 schema_meta 或归档清单
--      -- 原库**不删**，靠查询层 UNION 或归档清单对外提供"历史可查"
--      DETACH DATABASE arch;
-- ② 登录事件可在应用层"复制后删除"（无触发器限制），但要分批：
--      DELETE FROM login_event WHERE at < :cutoff LIMIT 500;  -- 循环执行
-- ③ 插件运行同理；删除前把 stderr_tail 截断为 4KB 可省 80% 空间。
-- ④ 归档后执行：VACUUM（需 2 倍磁盘空闲，务必先看水位）；
--    日常用 PRAGMA optimize / ANALYZE 维护统计信息。
--
-- 12.3 保留期建议（与设计 §3.1.2 一致）
-- ---------------------------------------------------------------------------
--   fact          热 24 个月 → 只读归档
--   audit_event   热 24 个月 → 归档（保留链锚，永久可验）
--   login_event   12 个月
--   plugin_run    6 个月
--   evidence      元数据永久；blob 90 天热 / 365 天温 / 7 年冷
--   finding       永久（体积小，且是追溯核心）
--
-- 12.4 归档验收
-- ---------------------------------------------------------------------------
--   · 归档前后总条数 = 在线条数 + 归档条数（差值为 0）
--   · 链校验：归档段 max(hash) 必须等于下一段首条的 prev_hash
--   · 归档后原库查询仍能按 ID 命中（走归档清单路由）
--   · 水位告警：>70% 预警、>80% 告警、>90% 停止接收新证据
-- =============================================================================

-- 文件结束。再次强调：以上 CREATE INDEX 未执行；执行前先跑 §0/§11 的核对语句。
