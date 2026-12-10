// 项目画像 API 客户端：扩展包 / 形态基线 / 能力选择 / 部署登记。
//
// 契约（服务端实现见 server/api_profile.cpp + db/008_profile.sql）：
//   GET /projects/{id}/profile   不存在记录时返回默认值（packs=["核心"]）+ exists=false
//   PUT /projects/{id}/profile   {packs,baseline,capabilities,deploy}
//
// 为什么这四项要落服务端：原先只在前端内存里，硬刷新即回默认值（黑盒/白盒都登记了该缺陷）。
// 统一返回 {ok,data,error,code,fixes,kind}，不抛异常：页面只按 ok 分支，
// 失败时用 error + fixes[0] 给出可执行下一步（API 契约 §0）。
import { get, request } from '@/api/client'

/** 核心包恒开：与服务端 kCorePack / rolepacks.CORE_PACK 一致 */
export const CORE_PACK_ID = '核心'

/** 服务端白名单（fixes 以外的第二道展示用；服务端仍是唯一裁判） */
export const PROFILE_PACKS = ['核心', '合规与隐私', '无障碍', '平台生态', '独立QA', '维护迁移']

/** 形态基线条目 id 契约：^[A-Z]{2,6}-B\d{2,3}$（与 server/api_profile.cpp 一致） */
export const BASELINE_ID_RE = /^[A-Z]{2,6}-B\d{2,3}$/

/**
 * 服务端无记录时的默认画像。
 * 注意：默认值仍由服务端返回（GET 不 404），这里只在「连服务端都拿不到」时兜底，
 * 避免出现两份互相矛盾的默认值。
 */
export function defaultProfile() {
  return { packs: [CORE_PACK_ID], baseline: [], capabilities: [], deploy: {} }
}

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

const profilePath = (id) => `/projects/${encodeURIComponent(String(id || ''))}/profile`

/** 读画像：data = {project,packs,baseline,capabilities,deploy,updated_at,updated_by,exists,is_default} */
export async function getProfile(id) {
  if (!id) {
    return {
      ok: false,
      data: null,
      error: '缺少项目 ID',
      code: 'CLIENT_PROJECT_REQUIRED',
      fixes: ['先选择项目，再读项目画像'],
      kind: 'invalid',
    }
  }
  return normalize(await get(profilePath(id)))
}

/** 组装请求体：只发契约字段，四个字段一律补齐（服务端要求 packs 含「核心」） */
function buildBody(payload) {
  const src = payload || {}
  const packs = (Array.isArray(src.packs) ? src.packs : [])
    .map((x) => String(x || '').trim())
    .filter(Boolean)
  if (!packs.includes(CORE_PACK_ID)) packs.unshift(CORE_PACK_ID)
  const baseline = (Array.isArray(src.baseline) ? src.baseline : [])
    .map((x) => String(x || '').trim())
    .filter(Boolean)
  const capabilities = (Array.isArray(src.capabilities) ? src.capabilities : [])
    .map((x) => String(x || '').trim())
    .filter(Boolean)
  const deploy = src.deploy && typeof src.deploy === 'object' && !Array.isArray(src.deploy)
    ? src.deploy
    : {}
  return { packs, baseline, capabilities, deploy }
}

/**
 * 写画像。PUT 是契约写法；若部署环境的 CORS 只放行 GET/POST（预检把 PUT 拦掉，
 * 浏览器报 Failed to fetch），自动退回服务端同义别名 POST，仍然落库。
 */
export async function saveProfile(id, payload) {
  if (!id) {
    return {
      ok: false,
      data: null,
      error: '缺少项目 ID',
      code: 'CLIENT_PROJECT_REQUIRED',
      fixes: ['先选择项目，再保存项目画像'],
      kind: 'invalid',
    }
  }
  const body = buildBody(payload)
  const path = profilePath(id)
  const first = await request('PUT', path, body)
  if (!first.ok && first.kind === 'network') {
    // 只对「连不上/预检被拦」退回 POST；超时和 4xx/5xx 不重试，避免把错误掩盖成慢
    return normalize(await request('POST', path, body))
  }
  return normalize(first)
}
