// 统一 API 客户端：唯一入口，禁止各页面自己 fetch
// 责任：base 解析、token 注入、超时、错误分级（DEP-B32）、离线降级探测
const DEFAULT_BASE = '/api/v1'
const TOKEN_KEY = 'ah.token'

export function apiBase() {
  const raw =
    (typeof window !== 'undefined' && window.__APP_CONFIG__ && window.__APP_CONFIG__.apiBase) ||
    import.meta.env.VITE_API_BASE ||
    DEFAULT_BASE
  return String(raw).replace(/\/$/, '')
}

export function getToken() {
  try {
    return sessionStorage.getItem(TOKEN_KEY) || ''
  } catch {
    return ''
  }
}

export function setToken(t) {
  try {
    if (t) sessionStorage.setItem(TOKEN_KEY, t)
    else sessionStorage.removeItem(TOKEN_KEY)
  } catch {}
}

export function clearToken() {
  setToken('')
}

/** 错误分级：把 5 类失败翻成可执行文案（不允许统一写"后端未启动"） */
export function classify(status, body, err) {
  if (err && (err.name === 'AbortError' || /abort/i.test(String(err.message)))) {
    return { kind: 'timeout', message: '服务器响应超时（可稍后重试或检查网络）', hint: '看 /deploy 的登录链路诊断' }
  }
  if (err && (err instanceof TypeError || /Failed to fetch|NetworkError/i.test(String(err.message)))) {
    return { kind: 'network', message: '无法连接服务器（网络或端口）', hint: '检查端口映射 / 监听地址 / TLS' }
  }
  const code = body && body.code ? String(body.code) : ''
  const serverMsg = (body && body.error) || ''
  if (status === 401) return { kind: 'auth', message: serverMsg || '未登录或登录已过期', hint: '重新登录', code }
  if (status === 403) return { kind: 'forbidden', message: serverMsg || '当前角色无此权限', hint: '联系验收方或换有权限的账号', code }
  if (status === 404) return { kind: 'notfound', message: serverMsg || '对象不存在或无权限访问', hint: '确认项目边界与对象 ID', code }
  if (status === 409) return { kind: 'conflict', message: serverMsg || '状态冲突（可能已被他人处理）', hint: '刷新后重试', code }
  if (status === 413) return { kind: 'toolarge', message: serverMsg || '上传内容过大', hint: '分片或压缩后重试', code }
  if (status === 422) return { kind: 'invalid', message: serverMsg || '请求内容不符合契约', hint: (body && body.fixes && body.fixes[0]) || '按 fixes 修正字段', code }
  if (status === 429) return { kind: 'ratelimit', message: '请求过于频繁', hint: '稍后重试', code }
  if (status >= 500) return { kind: 'server', message: serverMsg || '后端异常', hint: '查看服务端日志', code }
  return { kind: 'unknown', message: serverMsg || `请求失败（HTTP ${status}）`, hint: '', code }
}

async function parse(res) {
  const text = await res.text().catch(() => '')
  if (!text) return {}
  try {
    return JSON.parse(text)
  } catch {
    return { ok: false, error: text.slice(0, 200) }
  }
}

/**
 * @returns {Promise<{ok:boolean, data?:any, error?:string, code?:string, fixes?:string[], kind?:string, hint?:string, status?:number}>}
 */
export async function request(method, path, body, { timeoutMs = 15000, auth = true, raw = null, headers = {} } = {}) {
  const url = apiBase() + path
  const h = { ...headers }
  let payload = raw
  if (body !== undefined && body !== null && raw === null) {
    h['Content-Type'] = 'application/json'
    payload = JSON.stringify(body)
  }
  const token = auth ? getToken() : ''
  if (token) h['Authorization'] = 'Bearer ' + token

  const ctrl = new AbortController()
  const timer = setTimeout(() => ctrl.abort(), timeoutMs)
  try {
    const res = await fetch(url, { method, headers: h, body: payload, signal: ctrl.signal, credentials: 'include' })
    const data = await parse(res)
    if (res.ok && data && data.ok !== false) {
      return { ok: true, data: data.data !== undefined ? data.data : data, status: res.status }
    }
    // 服务端约定：业务失败也可能是 HTTP 200 + {"ok":false,"code":"ACC-401-00x"}（WB-07）
    // 只按 HTTP 状态分级会把"密码错误"错判成 unknown，导致会话失效分支永不触发。
    const bizCode = String((data && data.code) || '')
    let kind = ''
    if (bizCode.startsWith('ACC-401')) kind = 'auth'
    else if (bizCode.startsWith('ACC-403')) kind = 'forbidden'
    else if (bizCode.startsWith('ACC-404')) kind = 'notfound'
    else if (bizCode.startsWith('ACC-409')) kind = 'conflict'
    else if (bizCode.startsWith('ACC-422')) kind = 'invalid'
    else if (bizCode.startsWith('ACC-429')) kind = 'ratelimit'
    else if (bizCode.startsWith('ACC-5')) kind = 'server'
    if (kind) {
      const msg = (data && data.error) || '请求未通过'
      return { ok: false, status: res.status, error: msg, code: bizCode, fixes: data.fixes || [], kind, hint: (data.fixes || [])[0] || '' }
    }
    const cls = classify(res.status, data, null)
    return { ok: false, status: res.status, error: cls.message, code: cls.code, fixes: data.fixes || [], kind: cls.kind, hint: cls.hint }
  } catch (err) {
    const cls = classify(0, null, err)
    return { ok: false, status: 0, error: cls.message, kind: cls.kind, hint: cls.hint }
  } finally {
    clearTimeout(timer)
  }
}

export const get = (p, o) => request('GET', p, null, o)
export const post = (p, b, o) => request('POST', p, b, o)
export const del = (p, o) => request('DELETE', p, null, o)

/** multipart 上传（证据） */
export function upload(p, formData, { timeoutMs = 120000 } = {}) {
  return request('POST', p, null, { raw: formData, timeoutMs, headers: {} })
}

/** 后端是否可用（用于降级到本地演示），短超时 */
export async function probe(timeoutMs = 2500) {
  const r = await request('GET', '/health', null, { auth: false, timeoutMs })
  return r.ok
}

/** 游标分页助手：把 next_cursor 透传 */
export function withCursor(params) {
  const q = new URLSearchParams()
  for (const [k, v] of Object.entries(params || {})) {
    if (v !== undefined && v !== null && v !== '') q.set(k, String(v))
  }
  const s = q.toString()
  return s ? '?' + s : ''
}
