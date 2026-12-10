// 项目 / 项目成员 / 候选版本 API 客户端（D2-01 + D2-02）。
//
// 契约（服务端实现见 server/api_projects.cpp）：
//   GET    /projects                                 我是成员的项目（admin 全部）
//   POST   /projects {id,name,kind,form}             仅 admin/qs
//   GET    /projects/{id}
//   GET    /projects/{id}/members
//   POST   /projects/{id}/members {user_id, role}    仅 admin/qs
//   DELETE /projects/{id}/members/{user_id}          软删除（deleted_at）
//   GET    /candidates?project=&cursor=              keyset 游标
//   POST   /candidates {id,project,version,sha256,built_at,env}
//   POST   /candidates/{id}/freeze                   draft → frozen
//
// 统一返回 {ok,data,error,code,fixes,kind}，不抛异常：页面只按 ok 分支，
// 失败时用 error + fixes[0] 给出可执行下一步（API 契约 §0）。
import { del, get, post, withCursor } from '@/api/client'

/** 把 client.request 的结果收敛成固定五段式；成功时 error/code/fixes 清空 */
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

/** 列表响应统一为 {items:[], next_cursor:''}；兼容裸数组 / {items} / {data:[]} */
export function listItems(data) {
  if (Array.isArray(data)) return { items: data, next_cursor: '' }
  if (data && Array.isArray(data.items)) {
    return { items: data.items, next_cursor: data.next_cursor || '' }
  }
  if (data && Array.isArray(data.data)) return { items: data.data, next_cursor: '' }
  return { items: [], next_cursor: '' }
}

const projectPath = (id) => `/projects/${encodeURIComponent(String(id || ''))}`

// ------------------------------------------------------------------ 项目

/** 我是成员的项目（admin 全部）；data.items 为项目数组 */
export async function listProjects(cursor) {
  return normalize(await get('/projects' + withCursor({ cursor })))
}

/** 新建项目：只发契约字段（id 首字母大写、2–16 位），其余项目扩展信息由前端本地补齐 */
export async function createProject(payload) {
  const src = payload || {}
  const body = {
    id: String(src.id || '').trim(),
    name: String(src.name || '').trim(),
    kind: String(src.kind || '').trim(),
    form: String(src.form || '').trim(),
  }
  return normalize(await post('/projects', body))
}

/** 项目详情（含 member_count / candidate_count） */
export async function getProject(id) {
  return normalize(await get(projectPath(id)))
}

// ------------------------------------------------------------------ 项目成员

/** 项目成员列表；data.items 为 [{user_id,role,name,username,...}] */
export async function listMembers(id) {
  return normalize(await get(projectPath(id) + '/members'))
}

/** 增加成员 / 修改角色（服务端：已是成员 → 409，需先移除） */
export async function addMember(id, { user_id, role } = {}) {
  const body = {
    user_id: String(user_id || '').trim(),
    role: String(role || 'member').trim(),
  }
  return normalize(await post(projectPath(id) + '/members', body))
}

/** 移除成员（服务端为软删除：deleted_at/deleted_by，可再次授权复活） */
export async function removeMember(id, uid) {
  return normalize(await del(projectPath(id) + '/members/' + encodeURIComponent(String(uid || ''))))
}

// ------------------------------------------------------------------ 候选版本

/** 某项目下的候选版本（keyset 游标；project 必填） */
export async function listCandidates(project, cursor) {
  if (!project) {
    return {
      ok: false,
      data: null,
      error: '缺少项目 ID',
      code: 'CLIENT_PROJECT_REQUIRED',
      fixes: ['先选择项目，再拉候选版本'],
      kind: 'invalid',
    }
  }
  return normalize(await get('/candidates' + withCursor({ project, cursor })))
}

/**
 * 登记候选版本。payload 同时接受前端命名（sha/builtAt）与契约命名（sha256/built_at），
 * 发送时统一成 sha256 / built_at。
 */
export async function createCandidate(payload) {
  const src = payload || {}
  const body = {
    id: String(src.id || '').trim(),
    project: String(src.project || src.project_id || '').trim(),
    version: String(src.version || '').trim(),
    sha256: String(src.sha256 || src.sha || '').trim().toLowerCase(),
    built_at: String(src.built_at || src.builtAt || '').trim(),
  }
  if (src.env !== undefined && src.env !== null && src.env !== '') body.env = src.env
  return normalize(await post('/candidates', body))
}

/** 冻结候选版本（draft → frozen，仅声明内转移） */
export async function freezeCandidate(id) {
  return normalize(await post('/candidates/' + encodeURIComponent(String(id || '')) + '/freeze', {}))
}
