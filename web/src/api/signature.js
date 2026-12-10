// 签字 / 放行结论 API 客户端（白盒 WB-05：结论必须服务端化）
//
// 契约（服务端实现见 server/api_signature.cpp，表见 db/007_signature.sql）：
//   GET  /signatures/precheck?project=&candidate=
//        → { ok:true, data:{ signable, items:[{no,key,title,desc,ok,value,threshold,fix}],
//                            blockers:[], basis:{计数快照}, checked_at, candidate_status } }
//   GET  /signatures?project=&candidate=&cursor=
//        → { ok:true, data:{ items:[{id,project,candidate,kind,verdict,signer_role,note,
//                                   signed_at,basis}], next_cursor } }
//   POST /signatures {project,candidate,kind,verdict,note}
//        → 200 { ok:true, data:{id,...,base:basis} }
//        → 422 ACC-422-009 + fixes 逐条（服务端重算准入条件不通过）
//        → 409 ACC-409-002 同一候选重复签字；403 ACC-403-001 甲方只读
//
// 约定：所有请求走 api/client.js（唯一入口），不在这里直接 fetch；
//       本文件不做任何"本地判定可放行"的计算——可放行只由服务端 precheck/POST 决定。
import { get, post, withCursor } from '@/api/client'

/** 收敛成固定五段式：{ok,data,error,code,fixes,kind} */
function normalize(r) {
  if (!r) {
    return { ok: false, data: null, error: '无响应', code: '', fixes: [], kind: 'network' }
  }
  if (r.ok) {
    return { ok: true, data: r.data, error: '', code: '', fixes: [], kind: 'ok' }
  }
  return {
    ok: false,
    data: null,
    error: r.error || '请求失败',
    code: r.code || '',
    fixes: Array.isArray(r.fixes) ? r.fixes : [],
    kind: r.kind || 'unknown',
  }
}

/** 列表响应统一 {items, next_cursor}；容忍裸数组 / {items} / {data:[]} */
export function listItems(data) {
  if (Array.isArray(data)) return { items: data, next_cursor: '' }
  if (data && Array.isArray(data.items)) {
    return { items: data.items, next_cursor: data.next_cursor || '' }
  }
  if (data && Array.isArray(data.data)) return { items: data.data, next_cursor: '' }
  return { items: [], next_cursor: '' }
}

/** 服务端算出的准入条件（唯一权威；页面只负责展示，不自行判定） */
export async function precheck(project, candidate) {
  if (!project || !candidate) {
    return {
      ok: false,
      data: null,
      error: '缺少 project 或 candidate，无法做服务端准入校验',
      code: 'CLIENT_ARGS',
      fixes: ['先选择项目与候选版本（冻结态）再刷新'],
      kind: 'invalid',
    }
  }
  return normalize(
    await get('/signatures/precheck' + withCursor({ project, candidate })),
  )
}

/** 历史签字（项目边界由服务端 token 决定） */
export async function listSignatures({ project = '', candidate = '', cursor = '' } = {}) {
  return normalize(await get('/signatures' + withCursor({ project, candidate, cursor })))
}

/**
 * 提交签字：kind=accept/reject，verdict=pass/fail 只是"声明"。
 * 服务端会重算准入条件，不满足一律 422 + fixes，绝不因为前端传了 pass 就通过。
 */
export async function createSignature({ project, candidate, kind = 'accept', verdict = 'pass', note = '' } = {}) {
  const body = {
    project: String(project || '').trim(),
    candidate: String(candidate || '').trim(),
    kind: String(kind || 'accept').trim(),
    verdict: String(verdict || 'pass').trim(),
    note: String(note || ''),
  }
  if (!body.project || !body.candidate) {
    return {
      ok: false,
      data: null,
      error: '缺少 project 或 candidate',
      code: 'CLIENT_ARGS',
      fixes: ['选择项目与候选版本后再签字'],
      kind: 'invalid',
    }
  }
  return normalize(await post('/signatures', body))
}
