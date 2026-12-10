// 审计查询 / 链路复核 API 客户端（WB-03，契约 §8）。
//
// 服务端（server/api_audit.cpp）：
//   GET /audit?target=&actor=&action=&cursor=&limit=50
//       → { ok, items:[{seq,at,actor,role,action,target,detail,hash,prev_hash}],
//           next_cursor, total }
//   GET /audit/verify
//       → { ok, data:{events,tail_hash,ok,broken_at,problems} }
//   GET /audit/{seq}
//       → { ok, seq, at, ... }（单条，字段与列表项一致）
//
// 失败统一返回 { ok:false, error, code, fixes, kind }，页面按 ok 分支展示，
// 不把失败伪装成“暂无数据”。
import { get, withCursor } from '@/api/client'

const MAX_LIMIT = 200

function fail(r) {
  return {
    ok: false,
    error: r?.error || '请求失败',
    code: r?.code || '',
    fixes: Array.isArray(r?.fixes) ? r.fixes : [],
    kind: r?.kind || 'unknown',
    status: r?.status,
  }
}

function normalizeItem(raw) {
  const src = raw && typeof raw === 'object' ? raw : {}
  return {
    seq: Number(src.seq) || 0,
    at: String(src.at || ''),
    actor: String(src.actor || ''),
    role: String(src.role || ''),
    action: String(src.action || ''),
    target: String(src.target || ''),
    detail: String(src.detail || ''),
    hash: String(src.hash || ''),
    prev_hash: String(src.prev_hash || ''),
  }
}

/**
 * 审计列表（倒序游标分页）。
 * @returns {Promise<{ok:true,items:Array,next_cursor:string,total:number}
 *   | {ok:false,error:string,code:string,fixes:string[],kind:string}>}
 */
export async function listAudit({ target = '', actor = '', action = '', cursor = '', limit = 50 } = {}) {
  const q = withCursor({
    target: String(target || '').trim(),
    actor: String(actor || '').trim(),
    action: String(action || '').trim(),
    cursor: cursor || '',
    limit: Math.max(1, Math.min(Number(limit) || 50, MAX_LIMIT)),
  })
  const r = await get('/audit' + q)
  if (!r.ok) return fail(r)
  // 列表接口是顶层 items（无 data 包裹）；兼容 {data:{items}} 形态
  const d = r.data && typeof r.data === 'object' ? r.data : {}
  const items = Array.isArray(d.items) ? d.items : []
  return {
    ok: true,
    items: items.map(normalizeItem),
    next_cursor: String(d.next_cursor || ''),
    total: Number(d.total) || 0,
  }
}

/**
 * 全链复算。成功拿到 data（即使链本身 ok:false 也算请求成功）：
 *   {events, tail_hash, ok, broken_at, problems}
 */
export async function verifyAudit() {
  const r = await get('/audit/verify', { timeoutMs: 60000 })
  if (!r.ok) return fail(r)
  const d = r.data && typeof r.data === 'object' ? r.data : {}
  return {
    ok: true,
    events: Number(d.events) || 0,
    tail_hash: String(d.tail_hash || ''),
    chain_ok: d.ok === true,
    broken_at: d.broken_at === null || d.broken_at === undefined ? null : Number(d.broken_at),
    problems: Array.isArray(d.problems) ? d.problems.map(String) : [],
    problems_total: Number(d.problems_total) || (Array.isArray(d.problems) ? d.problems.length : 0),
  }
}

/** 单条审计事件（字段同列表项） */
export async function getAudit(seq) {
  const id = String(seq || '').trim()
  if (!/^[0-9]+$/.test(id)) {
    return { ok: false, error: 'seq 必须是正整数', code: 'CLIENT_SEQ_INVALID', fixes: [], kind: 'invalid' }
  }
  const r = await get('/audit/' + encodeURIComponent(id))
  if (!r.ok) return fail(r)
  const d = r.data && typeof r.data === 'object' && r.data.seq !== undefined ? r.data : r.data || {}
  return { ok: true, item: normalizeItem(d) }
}
