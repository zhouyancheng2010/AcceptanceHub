-- 006_guards.sql —— 数据层护栏（D2 白盒 WB-04 修复）
--
-- 问题：work_order.status 没有约束，直接 SQL 可以把 submitted 改成 verified、
--       甚至写成不存在的状态，且审计零新增。业务层状态机只能防"走接口"的路径，
--       防不住"绕过接口直接改库"。这里用触发器在数据层兜底。
--
-- 原则：只允许声明内的状态与转移；拒绝时 RAISE(ABORT)。

-- 1) 状态取值白名单
CREATE TRIGGER IF NOT EXISTS trg_work_order_status_insert
BEFORE INSERT ON work_order
FOR EACH ROW
WHEN NEW.status NOT IN ('open', 'acked', 'submitted', 'verified', 'rejected', 'closed')
BEGIN
  SELECT RAISE(ABORT, 'work_order.status 非法：只允许 open/acked/submitted/verified/rejected/closed');
END;

-- 2) 状态转移白名单（UPDATE）
--    合法转移：open→acked, acked→submitted, submitted→verified, submitted→rejected,
--              rejected→open, verified→closed
--    同状态更新（例如只改标题）放行；其余一律拒绝。
CREATE TRIGGER IF NOT EXISTS trg_work_order_status_update
BEFORE UPDATE OF status ON work_order
FOR EACH ROW
WHEN NEW.status <> OLD.status
 AND NOT (
      (OLD.status = 'open'      AND NEW.status = 'acked')
   OR (OLD.status = 'acked'     AND NEW.status = 'submitted')
   OR (OLD.status = 'submitted' AND NEW.status IN ('verified', 'rejected'))
   OR (OLD.status = 'rejected'  AND NEW.status = 'open')
   OR (OLD.status = 'verified'  AND NEW.status = 'closed')
 )
BEGIN
  SELECT RAISE(ABORT, 'work_order 非法状态转移：只允许 open→acked→submitted→verified/rejected，rejected→open，verified→closed');
END;

-- 3) 候选状态白名单（001 已有 CHECK，这里兜住直连写入的越界值）
CREATE TRIGGER IF NOT EXISTS trg_candidate_status_insert
BEFORE INSERT ON candidate
FOR EACH ROW
WHEN NEW.status NOT IN ('draft', 'frozen', 'superseded')
BEGIN
  SELECT RAISE(ABORT, 'candidate.status 非法：只允许 draft/frozen/superseded');
END;

-- 4) 审计表禁止改与删（若 001 未建，这里补一份，幂等）
CREATE TRIGGER IF NOT EXISTS trg_audit_no_update
BEFORE UPDATE ON audit_event
BEGIN
  SELECT RAISE(ABORT, 'audit_event 是 append-only：禁止 UPDATE');
END;

CREATE TRIGGER IF NOT EXISTS trg_audit_no_delete
BEFORE DELETE ON audit_event
BEGIN
  SELECT RAISE(ABORT, 'audit_event 是 append-only：禁止 DELETE');
END;

-- 5) 证据表禁止改 hash（内容寻址一旦写入不可改）
CREATE TRIGGER IF NOT EXISTS trg_evidence_no_rehash
BEFORE UPDATE OF sha256 ON evidence
FOR EACH ROW
WHEN NEW.sha256 <> OLD.sha256
BEGIN
  SELECT RAISE(ABORT, 'evidence.sha256 不可修改（内容寻址）');
END;
