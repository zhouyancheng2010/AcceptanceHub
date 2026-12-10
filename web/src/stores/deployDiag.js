/**
 * 登录链路诊断（只读诊断，不参与业务登录）。
 *
 * 目标：把「后端未启动」这一句笼统提示，拆成可定位的证据 ——
 *   网络 / 反代 / 后端 / 契约 / 账号 五类原因，每一类都指向一个具体动作。
 *
 * 边界（重要）：
 *   1. 本模块只做「诊断请求」，不读写会话、不调用 login/register 业务函数，
 *      业务链路仍是 web/src/api/auth.js → web/src/auth/session.js；
 *   2. 不引入第三方依赖，全部用浏览器原生 fetch / AbortController / localStorage；
 *   3. 无 window / localStorage 不可用时全部降级返回可展示的错误，不抛异常。
 *
 * 契约来源：docs/API契约_单一真源_V0.1.md（基础路径 /api/v1，错误 problem+json）；
 *   探针路径按现场 engserver 的 /api/* 约定，前缀不一致本身就是一类证据。
 */

/** API 业务前缀（同源部署时即 /api） */
export const API_PREFIX = '/api'
/** 诊断请求超时：故意长于 2.5s，才能观察到「4–5 秒但确实通」的后端 */
export const PROBE_TIMEOUT_MS = 10000
/** 前端常见健康探测超时；超过它就可能在抖动时误判「后端未启动」 */
export const SLOW_HEALTH_MS = 2500
/** 固定探针账号：失败无副作用，成功则创建（需后端删除） */
export const PROBE_ACCOUNT = 'probe-contract-check'
export const PROBE_ACCOUNT_JSON = 'probe-contract-check-json'
export const PROBE_PASS = '__probe__'
export const PROBE_REG_PASS = 'Probe@12345'
export const PROBE_DISPLAY_NAME = '契约探针'

/** 现场常见、容易残留的 apiBase 键（值可能覆盖当前部署地址） */
export const RESIDUAL_KEYS = [
  'ees:apiBase',
  'apiBase',
  'VITE_API_BASE',
  'ah.apiBase',
  'API_BASE',
  'api_base',
  'api_base_url',
  'apiUrl',
]

export const CATEGORIES = {
  network: { label: '网络', tone: 'danger' },
  proxy: { label: '反代', tone: 'warning' },
  backend: { label: '后端', tone: 'danger' },
  contract: { label: '契约', tone: 'warning' },
  account: { label: '账号', tone: 'info' },
  ok: { label: '正常', tone: 'success' },
}

/** 五类错误的判定表（页面常驻展示 + 报告引用） */
export const CATEGORY_ROWS = [
  {
    cat: 'network',
    label: '网络',
    tone: 'danger',
    evidence: 'TypeError: Failed to fetch / ERR_CONNECTION_REFUSED / ERR_SSL / AbortError',
    meaning: '连不上或被 TLS 重置',
    action: '查端口映射、容器监听 0.0.0.0、证书链；Network 面板看 net::ERR_*',
  },
  {
    cat: 'proxy',
    label: '反代',
    tone: 'warning',
    evidence: '404 且返回 HTML；302 跳登录页；500 + ECONNREFUSED',
    meaning: '/api 未转发或目标写错',
    action: '加 location /api/ → 后端容器名:端口；核对 /api 与 /api/v1 前缀',
  },
  {
    cat: 'backend',
    label: '后端',
    tone: 'danger',
    evidence: '502 / 503 / 504；500 + JSON problem',
    meaning: '后端崩溃或未就绪',
    action: 'docker ps + 容器日志 + healthcheck/depends_on；ready 后才放流量',
  },
  {
    cat: 'contract',
    label: '契约',
    tone: 'warning',
    evidence: '415 / 422 / 400；200 +「用户名至少 2 个字符」',
    meaning: '编码或字段名不一致',
    action: '比对 Content-Type（JSON vs form-urlencoded）与字段名；见 API契约文档',
  },
  {
    cat: 'account',
    label: '账号',
    tone: 'info',
    evidence: '200 + {"ok":false,"error":"账号不存在"} /「密码错误」',
    meaning: '链路已通，账号读不到',
    action: '查注册是否写库、两端是否读同一存储；「注册端占用、登录端不存在」= 两套路径',
  },
]

function judge(cat, verdict, evidence, action) {
  const meta = CATEGORIES[cat] || CATEGORIES.contract
  return { cat, catLabel: meta.label, tone: meta.tone, verdict, evidence, action }
}

function safeStorage() {
  try {
    if (typeof window === 'undefined' || !window.localStorage) return null
    // 某些浏览器在隐私模式下 setItem 会抛，这里只探测可读性
    const k = '__ah_diag_probe__'
    window.localStorage.setItem(k, '1')
    window.localStorage.removeItem(k)
    return window.localStorage
  } catch {
    return null
  }
}

function now() {
  if (typeof performance !== 'undefined' && typeof performance.now === 'function') return performance.now()
  return Date.now()
}

function str(v, max = 240) {
  return String(v ?? '').slice(0, max)
}

/** 把部署根地址 + /api/... 拼成完整 URL；基地址里若已带 /api 或 /api/v1 先剥掉 */
export function buildApiUrl(base, path) {
  const p = String(path || '').startsWith('/') ? String(path || '') : '/' + String(path || '')
  const b = String(base || '').trim().replace(/\/+$/, '')
  if (!b) return p
  const m = b.match(/^(.*?)\/api(?:\/v\d+)?$/i)
  const root = m ? m[1] : b
  return (root || '') + p
}

/** 读取构建期/运行时注入的 API 地址；都没有则视为同源 */
function readEnvBase() {
  try {
    const v = import.meta.env?.VITE_API_BASE
    return typeof v === 'string' ? v.trim() : ''
  } catch {
    return ''
  }
}

/**
 * 当前生效的 API 基地址。
 * auth.js 的 BASE='/api/v1' 是相对路径且未导出，因此同源场景统一显示「同源（/api）」，
 * 并在 notes 里注明真实常量，避免把 /api/v1 误写成 /api。
 */
export function resolveApiBase() {
  const win = typeof window !== 'undefined' ? window : null
  const loc = win?.location
  const origin = loc?.origin || ''
  const protocol = loc?.protocol || ''
  const notes = []
  const envBase = readEnvBase()
  const runtimeBase = win && win.__APP_CONFIG__ ? String(win.__APP_CONFIG__.apiBase || '') : ''

  let mode = 'same-origin'
  let rawBase = origin
  let source = '同源（/api）'
  let apiBaseDisplay = '同源（/api）'

  if (envBase) {
    mode = 'env'
    rawBase = envBase
    source = 'VITE_API_BASE（构建期注入）'
    apiBaseDisplay = envBase
    notes.push('构建期注入：改地址必须重新构建镜像，DEP-B29 不满足')
  } else if (runtimeBase) {
    mode = 'runtime'
    rawBase = runtimeBase
    source = 'window.__APP_CONFIG__.apiBase（运行时注入）'
    apiBaseDisplay = runtimeBase
  } else {
    source = "同源相对路径（web/src/api/auth.js 的 BASE）"
    notes.push("web/src/api/auth.js 的 BASE='/api/v1' 是相对路径且未导出 → 请求实际发往同源")
  }

  const probeBase = buildApiUrl(rawBase, '').replace(/\/+$/, '') || origin
  return {
    mode,
    source,
    origin,
    protocol,
    apiBaseDisplay,
    probeBase: mode === 'same-origin' ? origin : probeBase,
    notes,
    hasWindow: !!win,
  }
}

/** 扫描 localStorage 里所有含 api 的键（含已知残留键） */
export function scanApiKeys() {
  const storage = safeStorage()
  if (!storage) return { hits: [], scanned: 0, total: 0, error: '本机存储不可用（localStorage 被禁用或隐私模式）' }
  const hits = []
  let scanned = 0
  let total = 0
  try {
    total = storage.length
    for (let i = 0; i < total; i++) {
      const key = storage.key(i)
      if (!key) continue
      scanned++
      const known = RESIDUAL_KEYS.some((k) => k.toLowerCase() === key.toLowerCase())
      if (!known && !/api/i.test(key)) continue
      let value = ''
      try {
        value = String(storage.getItem(key) ?? '')
      } catch {
        value = '<读取失败>'
      }
      hits.push({
        key,
        value: str(value, 200),
        valueLength: value.length,
        known,
        localAddr: /(^|\/\/)(localhost|127\.0\.0\.1|0\.0\.0\.0)(:|\/|$)/i.test(value),
      })
    }
  } catch {
    return { hits: [], scanned, total, error: '扫描本机存储失败' }
  }
  hits.sort((a, b) => (a.known === b.known ? a.key.localeCompare(b.key) : a.known ? -1 : 1))
  return { hits, scanned, total, error: '' }
}

/** 清除命中的键（只清含 api 的键，不碰业务数据） */
export function clearApiKeys(keys) {
  const storage = safeStorage()
  if (!storage) return { removed: [], error: '本机存储不可用，无法清除' }
  const removed = []
  for (const key of keys || []) {
    if (!key || typeof key !== 'string') continue
    if (!/api/i.test(key) && !RESIDUAL_KEYS.some((k) => k.toLowerCase() === key.toLowerCase())) continue
    try {
      if (storage.getItem(key) !== null) {
        storage.removeItem(key)
        removed.push(key)
      }
    } catch {
      /* 单键失败不影响其余键 */
    }
  }
  return { removed, error: '' }
}

/**
 * 带耗时与错误类型的一次请求。
 * 返回 res 结构统一，供 classify* 判定；任何异常都转成数据，不抛出。
 */
export async function timedRequest(url, { method = 'GET', headers, body, timeout = PROBE_TIMEOUT_MS } = {}) {
  const started = now()
  const base = {
    url,
    method,
    status: 0,
    ok: false,
    elapsedMs: 0,
    text: '',
    json: null,
    contentType: '',
    errorName: '',
    errorMessage: '',
    timedOut: false,
  }
  if (typeof fetch !== 'function') {
    return { ...base, errorName: 'NoFetch', errorMessage: '当前环境没有 fetch，无法探测' }
  }
  const ctrl = typeof AbortController === 'function' ? new AbortController() : null
  const timer = ctrl ? setTimeout(() => ctrl.abort(), timeout) : null
  try {
    const res = await fetch(url, {
      method,
      headers,
      body,
      signal: ctrl ? ctrl.signal : undefined,
      cache: 'no-store',
      credentials: 'same-origin',
    })
    let text = ''
    try {
      text = await res.text()
    } catch {
      text = ''
    }
    let json = null
    try {
      json = text ? JSON.parse(text) : null
    } catch {
      json = null
    }
    return {
      ...base,
      status: res.status,
      ok: res.ok,
      elapsedMs: Math.round(now() - started),
      text: str(text, 800),
      json,
      contentType: res.headers?.get ? res.headers.get('content-type') || '' : '',
    }
  } catch (e) {
    const name = e?.name || 'Error'
    return {
      ...base,
      elapsedMs: Math.round(now() - started),
      errorName: name,
      errorMessage: str(e?.message || e, 300),
      timedOut: name === 'AbortError',
    }
  } finally {
    if (timer) clearTimeout(timer)
  }
}

function looksHtml(text) {
  return /<html|<!doctype|<body/i.test(String(text || ''))
}

/** 从任意响应体里抽一句可读错误（兼容 ok/error、problem+json 的 message） */
export function extractErrorBody(value) {
  if (!value) return ''
  if (typeof value === 'string') return value.trim().slice(0, 240)
  const obj = value
  const cand =
    obj.error ??
    obj.message ??
    obj.msg ??
    obj.detail ??
    obj.data?.error ??
    obj.data?.message ??
    ''
  if (typeof cand === 'string' && cand.trim()) return cand.trim().slice(0, 240)
  if (Array.isArray(obj.errors) && obj.errors.length) {
    return obj.errors
      .map((x) => (typeof x === 'string' ? x : x?.message || JSON.stringify(x)))
      .join('；')
      .slice(0, 240)
  }
  if (obj.code) return String(obj.code)
  try {
    return JSON.stringify(obj).slice(0, 240)
  } catch {
    return ''
  }
}

/** 健康探测的判定：状态码 / 错误类型 / 耗时三要素 */
export function classifyHealth(res) {
  if (!res) return judge('network', '未执行', '没有响应', '先点「测一次 health」')
  if (res.errorName === 'AbortError') {
    return judge(
      'network',
      `超时（>${PROBE_TIMEOUT_MS}ms）`,
      'AbortError：连接建立了但响应没回来，或 TLS 握手卡住',
      'curl 直连后端端口看是否 4–5s；再查反代 proxy_read_timeout、后端阻塞与 TLS 重置',
    )
  }
  if (res.errorName) {
    return judge(
      'network',
      `${res.errorName}：网络或 TLS 失败`,
      res.errorMessage || 'fetch 直接失败，请求没到应用层',
      '查端口映射与容器监听 0.0.0.0、证书链、CORS；Network 面板看 net::ERR_*；curl 直连复核',
    )
  }
  const status = Number(res.status)
  if (status === 200) {
    if (res.elapsedMs > SLOW_HEALTH_MS) {
      return judge(
        'network',
        `200，但 ${res.elapsedMs}ms > 2500ms：前端若用 2.5s 超时会误判「后端未启动」`,
        '健康检查偶发慢/抖动（TLS 重置、连接池、后端阻塞）',
        '把前端探测超时抬到 >10s 并做重试/退避；同时查后端耗时与反代 keepalive，不要把抖动判成未启动',
      )
    }
    return judge('ok', `200，${res.elapsedMs}ms`, '健康检查正常', '继续查登录接口；健康不等于账号可读（见第 4 项）')
  }
  if (status === 404) {
    return judge(
      'proxy',
      '404：路径未转发（或前后端前缀不一致）',
      looksHtml(res.text) ? '返回 HTML，说明请求打到了前端静态服务器/别的服务，而非后端' : '后端没有这个路径',
      '反代加 location /api/ → 后端；核对前缀（本仓库业务客户端用 /api/v1，探针用 /api）；404 页若来自 Tomcat/其他框架，说明端口被别的服务占用',
    )
  }
  if (status === 502 || status === 503 || status === 504) {
    return judge(
      'backend',
      `${status}：网关通、后端不可用`,
      '反代能连上，但 upstream 连不上或未就绪',
      'docker ps + 容器日志；加 healthcheck / depends_on；确认后端监听 0.0.0.0 且端口映射正确',
    )
  }
  if (status === 500) {
    const proxyHint = /ECONNREFUSED|ENOTFOUND|EAI_AGAIN|proxy|upstream/i.test(res.text || '')
    return proxyHint
      ? judge(
          'proxy',
          '500：反代转发失败（upstream 拒绝连接）',
          '错误体里出现 ECONNREFUSED/proxy 字样，说明是转发目标不可达',
          '核对反代 upstream 主机名与端口（容器名而非 localhost）；确认后端已在监听',
        )
      : judge('backend', '500：后端内部异常', '请求已到后端，后端自己报错', '看后端日志与 trace_id；对照 docs/API契约 的错误码')
  }
  if (status === 401 || status === 403) {
    return judge(
      'proxy',
      `${status}：被网关/反代鉴权拦截`,
      '健康检查一般不需要鉴权，被拦说明前面还有一层认证或 WAF',
      '把 /api/health 加入反代白名单；或改用带鉴权的探测（并确认探测本身不被 401 误导）',
    )
  }
  if (status >= 300 && status < 400) {
    return judge(
      'proxy',
      `${status}：被重定向（疑似反代/统一登录拦截）`,
      '3xx 通常是把 API 当成受保护页面',
      '关掉对 /api/ 的 SPA/登录重定向；确认 location /api/ 优先于 location /',
    )
  }
  if (status === 415 || status === 400 || status === 422) {
    return judge('contract', `${status}：请求格式不被接受`, '状态码指向字段/编码契约', '核对请求头与字段名；健康检查不应要求业务参数')
  }
  if (status === 429) {
    return judge('backend', '429：限流/过载', '后端在退避', '看 Retry-After 与限流配置；不要把限流显示成「未启动」')
  }
  return judge('contract', `${status}：未覆盖的状态码`, res.text ? str(res.text, 120) : '无响应体', '补一条判定规则；先看响应体与反代日志')
}

/** 登录探测的判定：严格按「HTTP 通不通」与「账号可不可读」分开 */
export function classifyLogin(res) {
  if (!res) return judge('network', '未执行', '没有响应', '先输入账号并点「只测登录接口连通性」')
  if (res.errorName === 'AbortError') {
    return judge(
      'network',
      `超时（>${PROBE_TIMEOUT_MS}ms）`,
      'AbortError：请求发出去了但没等到响应',
      '查后端耗时与反代 proxy_read_timeout；前端探测超时不能短于后端 p99，否则误判未启动',
    )
  }
  if (res.errorName) {
    return judge(
      'network',
      `${res.errorName}：网络或 TLS 失败`,
      res.errorMessage || '没到应用层',
      '查端口映射、监听地址 0.0.0.0、TLS 证书与 CORS；curl 直连登录接口复核',
    )
  }
  const status = Number(res.status)
  if (status === 404) {
    return judge(
      'proxy',
      '404：登录路径未转发',
      looksHtml(res.text) ? '返回 HTML → 被前端静态服务器/SPA 回退接住了' : '反代没有 /api/auth/login 这条转发',
      '加 location /api/；核对前缀（/api/auth/login 与 /api/v1/auth/login 不是同一个地址）',
    )
  }
  if (status === 502 || status === 503 || status === 504) {
    return judge('backend', `${status}：网关通、后端不可用`, '反代在，upstream 不在', '看容器状态与日志；确认后端已 ready 再放流量')
  }
  if (status === 500) {
    return /ECONNREFUSED|upstream|proxy/i.test(res.text || '')
      ? judge('proxy', '500：反代转发失败', 'upstream 拒绝连接', '核对反代 upstream 主机名/端口')
      : judge('backend', '500：后端异常', '请求已到后端', '看后端日志与 trace_id')
  }
  if (status === 401) {
    return judge('account', '401：账号或口令被拒', '接口存在且可访问，鉴权层返回 401', '链路通；查账号数据与口令策略，不要把 401 当成「未启动」')
  }
  if (status === 415) {
    return judge('contract', '415：Content-Type 不被接受', '登录接口要求 form-urlencoded，前端发了 JSON', '改 Content-Type 与 body 编码（URLSearchParams），字段名对齐后端')
  }
  if (status === 422 || status === 400) {
    return judge(
      'contract',
      `${status}：字段/编码不符`,
      `响应：${extractErrorBody(res.json) || str(res.text, 120) || '空'}`,
      '核对字段名与编码；对照后端契约的必填项',
    )
  }
  if (status === 429) {
    return judge('backend', '429：失败次数限流', '账号锁定/退避', '等 Retry-After；检查失败锁定策略')
  }
  if (status >= 300 && status < 400) {
    return judge('proxy', `${status}：被重定向`, '疑似统一登录或 SPA 回退拦截了 /api', '确认 location /api/ 优先，且 API 不参与页面重定向')
  }
  if (status === 200) {
    const json = res.json
    if (!json && looksHtml(res.text)) {
      return judge(
        'proxy',
        '200 但返回 HTML（SPA 回退）',
        '请求被前端 index.html 接住，后端根本没收到',
        '反代必须让 location /api/ 优先于 try_files / index.html',
      )
    }
    if (json && json.ok === true) {
      return judge(
        'backend',
        '异常：故意错误的口令登录成功（后端未校验口令）',
        '探针口令 __probe__ 必然错误，仍返回 ok:true',
        '立即排查口令校验逻辑；这是安全问题，不是连通性问题',
      )
    }
    const err = extractErrorBody(json) || str(res.text, 200)
    if (/不存在|未注册|未找到|not.?found|no.?such|unknown|invalid.?account|用户不存在|账号不存在/i.test(err)) {
      return judge(
        'account',
        /账号不存在/.test(err) ? '账号不存在（注册链路问题）' : `账号不存在（${err}）`,
        '200 + ok:false：HTTP 链路已经通了，是账号数据/读取路径的问题',
        '查注册是否真的写库成功、注册端与登录端是否读同一存储/库表；「注册端已占用、登录端不存在」= 两套读取路径',
      )
    }
    if (/密码|口令|password|passwd|credential|incorrect|wrong/i.test(err)) {
      return judge(
        'account',
        `账号存在、口令被拒（${err}）→ 登录链路通`,
        '200 + ok:false 且错误指向口令：账号可读，链路正常',
        '链路正常；若现场反馈「账号不存在」，核对注册端与登录端数据源是否一致（同一账号注册端已占用说明写入成功）',
      )
    }
    if (!json && res.text) {
      return judge('contract', '200 但响应不是 JSON', str(res.text, 120), '后端实际返回了 HTML/纯文本；先确认命中的是哪个服务（可能被别的程序占了端口）')
    }
    return judge(
      'contract',
      `200 但响应不符合契约（${err || '既无 ok 也无 error'}）`,
      '缺 ok/error 字段，前端无法区分账号不存在与密码错误',
      '按契约补 code/message（problem+json）；不要用 HTTP 200 表示业务失败却不带原因',
    )
  }
  return judge('contract', `${status}：未覆盖的状态码`, str(res.text, 120) || '无响应体', '补判定规则；先看反代/后端日志')
}

/** 注册探测的判定：编码格式是重点 */
export function classifyRegister(res, kind = 'form') {
  const label = kind === 'json' ? 'JSON' : 'form-urlencoded'
  if (!res) return judge('network', '未执行', '没有响应', '先点「测 form-urlencoded 注册」')
  if (res.errorName === 'AbortError') {
    return judge('network', `超时（>${PROBE_TIMEOUT_MS}ms）`, 'AbortError', '查后端耗时与反代超时')
  }
  if (res.errorName) {
    return judge('network', `${res.errorName}：网络或 TLS 失败`, res.errorMessage || '没到应用层', '查端口映射、监听地址与证书')
  }
  const status = Number(res.status)
  if (status === 404) {
    return judge('proxy', '404：注册路径未转发', looksHtml(res.text) ? '返回 HTML' : '反代没有 /api/auth/register', '加 location /api/；核对前缀（/api vs /api/v1）')
  }
  if (status === 502 || status === 503 || status === 504) {
    return judge('backend', `${status}：后端不可用`, '反代在前面，后端没就绪', '看容器状态与日志')
  }
  if (status === 415) {
    return judge('contract', `415：不接受 ${label}`, 'Content-Type 被拒', '改成后端要求的编码（form-urlencoded 用 URLSearchParams）')
  }
  if (status === 400 || status === 422) {
    return judge('contract', `${status}：字段/校验不符`, extractErrorBody(res.json) || str(res.text, 160), '逐字段比对后端契约（字段名、长度、编码）')
  }
  if (status === 409) {
    return judge('account', '409：探针账号已存在', '此前跑过契约自检，账号已创建', '让后端删除探针账号 probe-contract-check 后重测')
  }
  if (status === 200 || status === 201 || status === 204) {
    const json = res.json
    if (json && json.ok === false) {
      const err = extractErrorBody(json) || str(res.text, 200)
      if (/已存在|已占用|被占用|重复|exists|duplicate/i.test(err)) {
        return judge('account', `账号已存在（${err}）`, '探针名重复，或注册端读取路径与登录端不一致', '让后端删除探针账号后重测；同时用第 4 项核对登录端是否也认为它存在')
      }
      if (/用户名|username|至少|长度|字符|必填|required|invalid/i.test(err)) {
        return kind === 'json'
          ? judge(
              'contract',
              `编码/字段未被接受：${err}`,
              '前端发 JSON，后端按表单解析 → 读不到 username，于是报「用户名至少 2 个字符」这类与真实原因无关的错',
              '改用 application/x-www-form-urlencoded（URLSearchParams），字段名与后端一致；后端也应对未知 Content-Type 返回 415',
            )
          : judge(
              'contract',
              `form-urlencoded 仍被拒：${err}`,
              '编码对了但字段名/校验规则仍不一致',
              '按后端契约核对字段名（username/name/pass）与最小长度；用 curl -d 复核',
            )
      }
      return judge('contract', `200 + ok:false：${err}`, '业务层拒绝，需对照契约', '核对字段与规则；不要把业务校验失败显示成「后端未启动」')
    }
    if (!json && looksHtml(res.text)) {
      return judge('proxy', '200 但返回 HTML（SPA 回退）', '请求被前端接住', '让 location /api/ 优先于 index.html')
    }
    return judge(
      'account',
      `注册成功（${status}）`,
      '探针账号已被创建，说明该编码格式被后端接受',
      `请在后端删除探针账号（${kind === 'json' ? PROBE_ACCOUNT_JSON : PROBE_ACCOUNT}），避免污染账号表`,
    )
  }
  if (status >= 300 && status < 400) {
    return judge('proxy', `${status}：被重定向`, '疑似被登录页/反代拦截', '确认 /api/ 不参与页面重定向')
  }
  return judge('contract', `${status}：未覆盖的状态码`, str(res.text, 120) || '无响应体', '补判定规则；先看反代/后端日志')
}

/** 健康探测一次 */
export async function probeHealth(base, { timeout = PROBE_TIMEOUT_MS } = {}) {
  const url = buildApiUrl(base, API_PREFIX + '/health')
  const res = await timedRequest(url, {
    method: 'GET',
    timeout,
    headers: { Accept: 'application/json, text/plain, */*' },
  })
  return { url, res, judge: classifyHealth(res) }
}

/** 登录连通性探测：故意错口令，不提交真实密码 */
export async function probeLogin(base, account, { timeout = PROBE_TIMEOUT_MS } = {}) {
  const url = buildApiUrl(base, API_PREFIX + '/auth/login')
  const payload = { name: String(account ?? ''), pass: PROBE_PASS }
  const body = JSON.stringify(payload)
  const res = await timedRequest(url, {
    method: 'POST',
    timeout,
    headers: { 'Content-Type': 'application/json' },
    body,
  })
  return { url, body, res, judge: classifyLogin(res) }
}

function registerBody(kind, username) {
  const fields = {
    username,
    name: PROBE_DISPLAY_NAME,
    password: PROBE_REG_PASS,
    password2: PROBE_REG_PASS,
  }
  if (kind === 'json') return { body: JSON.stringify(fields), contentType: 'application/json' }
  return { body: new URLSearchParams(fields).toString(), contentType: 'application/x-www-form-urlencoded; charset=UTF-8' }
}

async function probeRegister(base, kind, username, timeout) {
  const url = buildApiUrl(base, API_PREFIX + '/auth/register')
  const { body, contentType } = registerBody(kind, username)
  const res = await timedRequest(url, {
    method: 'POST',
    timeout,
    headers: { 'Content-Type': contentType, Accept: 'application/json' },
    body,
  })
  return {
    kind,
    label: kind === 'json' ? 'JSON（前端当前格式）' : 'form-urlencoded（后端契约）',
    url,
    body,
    contentType,
    res,
    judge: classifyRegister(res, kind),
  }
}

export function probeRegisterForm(base, { timeout = PROBE_TIMEOUT_MS } = {}) {
  return probeRegister(base, 'form', PROBE_ACCOUNT, timeout)
}

export function probeRegisterJson(base, { timeout = PROBE_TIMEOUT_MS } = {}) {
  return probeRegister(base, 'json', PROBE_ACCOUNT_JSON, timeout)
}

/** 5 次探测的汇总：最慢 / 平均 / 慢于 2.5s 的次数 */
export function summarizeHealth(rows) {
  const list = (Array.isArray(rows) ? rows : []).filter(Boolean)
  if (!list.length) return null
  const times = list.map((r) => Number(r.res?.elapsedMs) || 0)
  const ok = list.filter((r) => Number(r.res?.status) === 200).length
  const slow = list.filter((r) => (Number(r.res?.elapsedMs) || 0) > SLOW_HEALTH_MS).length
  const worst = list.reduce((a, b) => ((Number(b.res?.elapsedMs) || 0) > (Number(a.res?.elapsedMs) || 0) ? b : a))
  return {
    count: list.length,
    ok,
    failed: list.length - ok,
    slow,
    min: Math.min(...times),
    max: Math.max(...times),
    avg: Math.round(times.reduce((a, b) => a + b, 0) / times.length),
    worst,
  }
}

/** 页面顶部一句话摘要（所有维度取最坏） */
export function summarizeDiag({ health, login, contract }) {
  const items = []
  const rows = (health?.rows || []).filter(Boolean)
  if (rows.length) {
    const s = summarizeHealth(rows)
    const badRow = rows.find((r) => Number(r.res?.status) !== 200) || null
    items.push({
      cat: badRow ? badRow.judge.cat : s.slow ? 'network' : 'ok',
      text: `health ${s.ok}/${s.count} 通过${s.slow ? ` · ${s.slow} 次 >2.5s` : ''}${s.failed ? ` · 失败 ${s.failed}` : ''}`,
    })
  }
  if (login?.result) items.push({ cat: login.result.judge.cat, text: `登录 → ${login.result.judge.catLabel}` })
  if ((contract?.rows || []).length) {
    const rows = contract.rows
    const formRow = rows.find((r) => r.kind === 'form') || rows[rows.length - 1]
    const anyContract = rows.some((r) => r.judge.cat === 'contract')
    const created = rows.some((r) => /^注册成功/.test(r.judge.verdict))
    if (anyContract) items.push({ cat: 'contract', text: '契约 → 编码不符' })
    else if (created) items.push({ cat: 'ok', text: '契约 → 编码可用' })
    // 404/502/网络失败时还没走到编码判定，不能写成「编码可用」
    else items.push({ cat: formRow.judge.cat, text: `契约 → ${formRow.judge.catLabel}（未判定）` })
  }
  if (!items.length) return { tone: 'info', text: '未检测', items: [] }
  const order = ['network', 'backend', 'proxy', 'contract', 'account', 'ok']
  const worst = items
    .map((i) => i.cat)
    .sort((a, b) => order.indexOf(a) - order.indexOf(b))[0]
  return { tone: CATEGORIES[worst]?.tone || 'info', text: items.map((i) => i.text).join(' · '), items }
}

/** 小时:分:秒，用于证据时间戳（不引日期库） */
export function timeStamp(d = new Date()) {
  const p = (n) => String(n).padStart(2, '0')
  return `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`
}
