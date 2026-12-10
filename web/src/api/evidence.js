// 证据 API 客户端：本地算 SHA256 → 上传 → 服务端复算并返回权威 sha256。
//
// 与后端契约（D1 §6）对齐：
//   POST /evidence/upload   multipart: project, candidate, target, sha256, file
//     → { ok:true, data:{ evidence_id, sha256, size, stored, idempotent, target, ... } }
//     失败：422 声明不一致（fixes 内含服务端复算值）/ 422 空文件 / 413 >100MB
//   GET  /evidence/{id}/verify → { ok:true, data:{ match, computed_sha256, ... } }
//
// 约定：本项目里所有请求都走 api/client.js，不在这里直接 fetch；
//       令牌优先取当前登录会话（session.token），再同步给 client.js 的令牌槽。
import { get, setToken, upload as uploadMultipart } from '@/api/client'
import { session } from '@/auth/session'
import { sha256File } from '@/utils/file-hash'

const MAX_BYTES = 100 * 1024 * 1024

/** 把登录会话里的令牌同步给 api/client.js（client 的唯一令牌槽是 sessionStorage）。 */
function syncAuth() {
  try {
    if (session && session.token) setToken(session.token)
  } catch {
    /* sessionStorage 不可用时交给 client 自己处理 */
  }
}

function fail(error, fixes = [], kind = 'invalid', extra = {}) {
  return { ok: false, error, fixes, kind, ...extra }
}

/**
 * 上传证据：先算本地 SHA256，再 multipart 上传，由服务端复算并返回权威 SHA256。
 *
 * @param {object} opts
 * @param {string} opts.project   项目 ID（如 ENG）
 * @param {string} [opts.candidate] 候选 ID（如 C-ENG-101；后端要求 candidate.id）
 * @param {string} [opts.target]  证据挂载对象（缺口 / 工单 ID）
 * @param {File}   opts.file      证据文件
 * @param {(percent:number, phase:'hash'|'upload'|'done')=>void} [opts.onProgress]
 * @returns {Promise<{ok:boolean, data?:object, error?:string, kind?:string, fixes?:string[],
 *                    local_sha256?:string, status?:number}>}
 */
export async function uploadEvidence({ project, candidate = '', target = '', file, onProgress } = {}) {
  if (!project) {
    return fail('缺少 project：无法确定证据归属项目', ['传入 project（项目 ID，例如 ENG）'])
  }
  if (!file) {
    return fail('没有选择证据文件', ['选择一个文件后再上传'])
  }
  if (file.size === 0) {
    return fail('空文件不算证据（0 字节）', ['换一个非空文件；0 字节截图/日志没有证明力'], 'empty')
  }
  if (file.size > MAX_BYTES) {
    return fail('证据超过 100MB 上限', ['压缩后重传；>100MB 的分片上传留 D2'], 'toolarge', { status: 413 })
  }

  const notify = typeof onProgress === 'function' ? onProgress : () => {}
  syncAuth()

  let localSha = ''
  try {
    notify(0, 'hash')
    // 0 → 55%：读取文件 + WebCrypto 计算本地 SHA256
    localSha = await sha256File(file, (p) => notify(Math.round(p * 55), 'hash'))
  } catch (e) {
    return fail(
      '计算本地 SHA256 失败：' + (e?.message || '未知错误'),
      ['确认用 https 或 localhost 打开页面（WebCrypto 只在安全上下文可用）'],
      'hash',
    )
  }

  notify(60, 'upload')
  const form = new FormData()
  form.append('project', project)
  form.append('candidate', candidate || '')
  form.append('target', target || '')
  form.append('sha256', localSha)
  form.append('file', file, file.name)

  // upload() 内部走 client.request：注入 Bearer、统一错误分级、返回 fixes
  const res = await uploadMultipart('/evidence/upload', form, { timeoutMs: 180000 })
  if (res.ok) {
    notify(100, 'done')
    return { ...res, local_sha256: localSha }
  }
  // 422 声明不一致时，后端把“服务端复算=…，声明=…”放在 fixes[0] 里
  return { ...res, local_sha256: localSha }
}

/**
 * 复算证据：GET /evidence/{id}/verify。
 * @param {string} id evidence_id
 */
export async function verifyEvidence(id) {
  if (!id) return fail('缺少 evidence_id', ['先上传证据，拿到服务端返回的 evidence_id'])
  syncAuth()
  return get(`/evidence/${encodeURIComponent(id)}/verify`, { timeoutMs: 30000 })
}
