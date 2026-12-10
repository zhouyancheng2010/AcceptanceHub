// 会话模块：账号只存在服务端（PBKDF2 哈希落库），前端只持有服务端签发的 Bearer 令牌。
// 令牌存 sessionStorage（见 api/client.js）；本文件不保存口令、不保存本地账号库、不做口令比对。
// 演示账号仅在 DEV 且配置 VITE_DEMO_PASS 时出现，且一律走服务端 login()。
import { reactive } from 'vue'
import * as authApi from '@/api/auth'
import { clearToken, getToken } from '@/api/client'

const KEY = 'ah.session' // 仅会话级（随标签页关闭），只放 uid/name/role/projects，不含口令
export const IDLE_MINUTES = 30

/**
 * 演示一键登录：DEV 下允许 demo=admin 之类入口，但口令来自运行时环境变量
 * VITE_DEMO_PASS（构建产物里没有字面量）；未配置则该入口整体隐藏。
 * 生产构建 import.meta.env.DEV 为 false，本段被摇树删除。
 */
const DEMO_ACCOUNTS = [
  { username: 'admin', roleName: '管理员' },
  { username: 'qs', roleName: '验收方' },
  { username: 'dev', roleName: '开发' },
  { username: 'wb', roleName: '白盒' },
  { username: 'bb', roleName: '黑盒' },
  { username: 'client', roleName: '甲方（只读）' },
]

export function demoPassword() {
  if (!import.meta.env.DEV) return ''
  return String(import.meta.env.VITE_DEMO_PASS || '')
}

export function demoAccounts() {
  if (!import.meta.env.DEV || !demoPassword()) return []
  return DEMO_ACCOUNTS.map((a) => ({ ...a }))
}

let lastActive = Date.now()

export const session = reactive({
  user: null,
  idleLeft: IDLE_MINUTES * 60,
  // 'backend' = 已连接后端，账号多端共用；'local' = 离线演示（只沿用本标签页已有会话，不注册、不比对口令）
  mode: 'local',
  token: '',
})

export const ROLE_OPTIONS = [
  { value: 'dev', label: '开发', note: '可写源码与修复证据，不可改验收结论' },
  { value: 'wb', label: '白盒', note: '可写技术类缺口与证据' },
  { value: 'bb', label: '黑盒', note: '可写功能类缺口与证据，不读实现' },
  { value: 'qs', label: '验收方', note: '受控角色：由管理员邀请码授予' },
  { value: 'client', label: '甲方（只读）', note: '受控角色：由管理员邀请码授予' },
]

export function roleLabel(role) {
  return (
    { admin: '管理员', qs: '验收方', dev: '开发', wb: '白盒', bb: '黑盒', client: '甲方（只读）' }[role] ||
    role ||
    ''
  )
}

/** 管理员 = 全部权限（含签字、豁免审批、用户与邀请码管理） */
export function isAdmin() {
  return session.user?.role === 'admin'
}

function normalizeUser(data, account) {
  const src = data || {}
  const name = String(src.name || account || '').trim()
  const role = String(src.role || '')
  return {
    uid: String(src.uid || src.user_id || ''),
    username: String(account || src.username || name),
    name: name || String(account || ''),
    role,
    roleName: roleLabel(role),
    projects: Array.isArray(src.projects) ? src.projects.slice() : [],
  }
}

/** 唯一写入点：登录成功 / me 成功后落会话（uid/name/role/projects），口令与哈希都不进前端 */
export function applyUser(data, account) {
  const user = normalizeUser(data, account)
  session.user = user
  session.token = getToken()
  try {
    sessionStorage.setItem(KEY, JSON.stringify({ ...user, at: Date.now() }))
  } catch {}
  touch()
  return user
}

function forget() {
  session.user = null
  session.token = ''
  session.idleLeft = IDLE_MINUTES * 60
  try {
    sessionStorage.removeItem(KEY)
  } catch {}
  clearToken()
}

/** 启动时探测后端；有后端就用服务端账号体系（令牌校验走 /auth/me） */
export async function initAuth() {
  const up = await authApi.probeBackend()
  session.mode = up ? 'backend' : 'local'
  if (!up) {
    // 离线演示：只恢复本标签页已有会话（不创建账号、不比对口令）
    restore()
    return session.mode
  }
  if (!session.user) restore()
  const token = getToken()
  if (token) {
    const r = await authApi.me()
    if (r.ok && r.data) applyUser(r.data, session.user?.username)
    else if (r.kind === 'auth' || r.kind === 'forbidden') forget()
  }
  return session.mode
}

/** 路由守卫每次导航调用：令牌 + 会话都在（且未超时）才放行 */
export function restore() {
  const token = getToken()
  if (!token) return false
  try {
    const raw = sessionStorage.getItem(KEY)
    if (!raw) return false
    const obj = JSON.parse(raw)
    if (!obj || !obj.uid) return false
    if (Date.now() - (obj.at || 0) > IDLE_MINUTES * 60 * 1000) {
      forget()
      return false
    }
    session.user = normalizeUser(obj, obj.username)
    session.token = token
    touch()
    return true
  } catch {
    return false
  }
}

/**
 * 注册：只走服务端。local（离线演示）不允许注册——没有本地账号库。
 * 角色由服务端按邀请码 role_scope 授予；邀请码缺失/无效由服务端返回 error+fixes。
 */
export async function register({ username, name, password, invite } = {}) {
  if (session.mode !== 'backend') await initAuth()
  if (session.mode !== 'backend') {
    return {
      ok: false,
      kind: 'network',
      code: 'OFFLINE',
      error: '当前未连接服务端，本机模式不支持注册',
      fixes: ['先启动后端（GET /api/v1/health 返回 {"ok":true}）再注册', '账号只由服务端创建，前端不保存口令'],
    }
  }
  const account = String(username || name || '').trim()
  const r = await authApi.register({ name: account, pass: String(password || ''), invite })
  if (!r.ok) return r
  return { ok: true, data: r.data, message: '注册成功，请使用新账号登录' }
}

/**
 * 登录：一律走服务端 /auth/login（含 DEV 演示一键登录）。
 * 成功只设置令牌并返回 data；由调用方 applyUser() 落会话。
 */
export async function login(username, password) {
  const account = String(username || '').trim()
  if (!account) {
    return { ok: false, kind: 'invalid', code: 'EMPTY', error: '请输入账号', fixes: ['账号为服务端开户的用户名'] }
  }
  if (!String(password || '')) {
    return { ok: false, kind: 'invalid', code: 'EMPTY', error: '请输入密码', fixes: ['密码由服务端校验'] }
  }
  const r = await authApi.login(account, password)
  if (!r.ok) return r
  return { ok: true, data: r.data, status: r.status }
}

/** 改密：服务端校验旧口令并重新哈希（前端不做“新密码写本地”之类的事） */
export async function changePassword(oldPwd, newPwd, newPwd2) {
  if (!session.user) return { ok: false, message: '未登录' }
  if (String(newPwd || '').length < 8) return { ok: false, message: '新密码至少 8 位' }
  if (newPwd !== newPwd2) return { ok: false, message: '两次输入不一致' }
  if (newPwd === oldPwd) return { ok: false, message: '新密码不能与原密码相同' }
  const r = await authApi.changePassword(oldPwd, newPwd)
  if (!r.ok) {
    return { ok: false, message: r.error || '修改失败', code: r.code, kind: r.kind, fixes: r.fixes }
  }
  session.user.firstLogin = false
  try {
    sessionStorage.setItem(KEY, JSON.stringify({ ...session.user, at: Date.now() }))
  } catch {}
  return { ok: true }
}

/** 同步清本地会话，后台撤销服务端令牌（App.vue / 闲置超时都按同步调用） */
export function logout() {
  const token = session.token || getToken()
  const pending = token ? authApi.logout(token) : null
  forget()
  if (pending) pending.catch(() => {})
  return pending || Promise.resolve({ ok: true, skipped: true })
}

export function touch() {
  lastActive = Date.now()
  session.idleLeft = IDLE_MINUTES * 60
}

let idleTimer = null

export function stopIdle() {
  if (idleTimer) clearInterval(idleTimer)
  idleTimer = null
}

export function startIdleWatch(onTimeout) {
  stopIdle()
  idleTimer = setInterval(() => {
    if (!session.user) return
    const left = IDLE_MINUTES * 60 - Math.floor((Date.now() - lastActive) / 1000)
    session.idleLeft = Math.max(0, left)
    if (left <= 0) {
      logout()
      onTimeout && onTimeout()
    }
  }, 1000)
  return stopIdle
}

export function bindActivity() {
  const throttle = () => {
    if (session.user && Date.now() - lastActive > 5000) touch()
  }
  ;['mousemove', 'keydown', 'click', 'scroll'].forEach((e) =>
    window.addEventListener(e, throttle, { passive: true }),
  )
}
