// 账号接口客户端：只走服务端账号体系。
// 本文件不含任何本地口令比对、本地账号库或明文口令；令牌只由 api/client.js 存 sessionStorage。
// 契约：server/main.cpp handle_login / handle_register / handle_me / handle_logout。
// 错误一律透传 {ok:false,error,code,fixes,kind,hint,status}，由页面按 kind 分级展示。
import { get, post, setToken, getToken, clearToken, probe } from '@/api/client'

/** 登录：成功后只保存服务端签发的令牌（不保存口令/用户对象） */
export async function login(name, pass) {
  const body = { name: String(name || '').trim(), pass: String(pass || '') }
  const r = await post('/auth/login', body, { auth: false })
  if (!r.ok) return r
  const token = r.data && r.data.token
  if (!token) {
    return {
      ok: false,
      status: r.status,
      error: '服务端登录响应缺少 token',
      code: 'BAD_LOGIN_RESPONSE',
      fixes: ['检查 POST /api/v1/auth/login 的 data.token 字段'],
      kind: 'server',
    }
  }
  setToken(token)
  return { ok: true, data: r.data, status: r.status }
}

/**
 * 注销：带令牌请求服务端撤销（令牌只存 sha256，撤销即失效），然后清本地令牌。
 * explicitToken 供 session.logout() 先清会话、再后台撤销时使用。
 */
export async function logout(explicitToken) {
  const token = explicitToken || getToken()
  let r = { ok: true, data: { revoked: false }, skipped: true }
  if (token) {
    r = await post('/auth/logout', {}, {
      auth: false,
      timeoutMs: 5000,
      headers: { Authorization: 'Bearer ' + token },
    })
  }
  clearToken()
  return r
}

/** 当前登录用户（服务端以令牌解析，不信任前端任何身份字段） */
export async function me() {
  return get('/auth/me')
}

/** 注册：邀请码由服务端校验，角色由邀请码 role_scope 决定，前端不自行判定 */
export async function register({ name, pass, invite } = {}) {
  return post(
    '/auth/register',
    {
      name: String(name || '').trim(),
      pass: String(pass || ''),
      invite: String(invite || '').trim(),
    },
    { auth: false },
  )
}

/** 改密：服务端校验旧口令并重新哈希 */
export async function changePassword(oldPass, newPass) {
  return post('/auth/password', { old: String(oldPass || ''), pass: String(newPass || '') })
}

/** 后端可达性探测：成功 → 账号多端共用；失败 → 离线演示（只读已有会话） */
export async function probeBackend() {
  return probe()
}
