/**
 * 极简 CDP 驱动（离线环境没有 puppeteer/playwright，用 Node 26 内置 WebSocket + fetch）。
 *
 * 用法：
 *   node cdp.mjs <baseUrl> <label> [--session] [--shots <dir>] [--crawl]
 *     --session  先注入本机演示会话（产物构建用；dev 直接用 ?demo=admin 自动登录）
 *     --shots    截图输出目录
 *     --crawl    measurement 之后把全部路由走一遍，检查白屏 / 控制台报错
 */
import fs from 'node:fs'
import path from 'node:path'

const args = process.argv.slice(2)
const baseUrl = args[0] || 'http://127.0.0.1:5173'
const label = args[1] || 'dev'
const useSession = args.includes('--session')
const crawl = args.includes('--crawl')
const shotsDir = (() => {
  const i = args.indexOf('--shots')
  return i >= 0 ? args[i + 1] : null
})()

const CDP_PORT = process.env.CDP_PORT || '9222'
let msgId = 0
const pending = new Map()
let ws

function send(method, params = {}) {
  const id = ++msgId
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject, method })
    ws.send(JSON.stringify({ id, method, params }))
  })
}

const events = []
const netReq = new Map()
const consoleMsgs = []

function onEvent(msg) {
  const { method, params } = msg
  if (method === 'Network.responseReceived') {
    const r = params.response
    netReq.set(params.requestId, {
      url: r.url,
      type: params.type,
      status: r.status,
      mime: r.mimeType,
      encoded: r.encodedDataLength || 0,
      fromDiskCache: r.fromDiskCache,
      fromServiceWorker: r.fromServiceWorker,
    })
  } else if (method === 'Network.loadingFinished') {
    const rec = netReq.get(params.requestId)
    if (rec) rec.transfer = params.encodedDataLength
  } else if (method === 'Runtime.consoleAPICalled') {
    const text = (params.args || [])
      .map((a) => (a.value !== undefined ? String(a.value) : a.description || a.type))
      .join(' ')
    if (params.type === 'error' || params.type === 'warning') consoleMsgs.push({ kind: params.type, text })
  } else if (method === 'Runtime.exceptionThrown') {
    consoleMsgs.push({ kind: 'exception', text: params.exceptionDetails?.text || 'exception' })
  } else if (method === 'Log.entryAdded') {
    const e = params.entry
    if (e.level === 'error' || e.level === 'warning') consoleMsgs.push({ kind: 'log-' + e.level, text: e.text })
  }
  events.push({ method, params })
}

function connect(url) {
  return new Promise((resolve, reject) => {
    ws = new WebSocket(url)
    ws.onopen = () => resolve()
    ws.onerror = (e) => reject(new Error('ws error: ' + (e.message || 'unknown')))
    ws.onmessage = (ev) => {
      const msg = JSON.parse(ev.data)
      if (msg.id && pending.has(msg.id)) {
        const p = pending.get(msg.id)
        pending.delete(msg.id)
        if (msg.error) p.reject(new Error(p.method + ': ' + JSON.stringify(msg.error)))
        else p.resolve(msg.result)
      } else if (msg.method) {
        onEvent(msg)
      }
    }
  })
}

async function getPageWsUrl() {
  for (let i = 0; i < 40; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${CDP_PORT}/json/list`)).json()
      const page = list.find((t) => t.type === 'page' && t.webSocketDebuggerUrl)
      if (page) return page.webSocketDebuggerUrl
      const created = await (await fetch(`http://127.0.0.1:${CDP_PORT}/json/new?about:blank`, { method: 'PUT' })).json()
      if (created.webSocketDebuggerUrl) return created.webSocketDebuggerUrl
    } catch {}
    await new Promise((r) => setTimeout(r, 250))
  }
  throw new Error('Chrome CDP 页面未就绪')
}

async function evaluate(expr, awaitPromise = true) {
  const r = await send('Runtime.evaluate', {
    expression: expr,
    awaitPromise,
    returnByValue: true,
    userGesture: true,
  })
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.text + ' ' + (r.exceptionDetails.exception?.description || ''))
  return r.result?.value
}

async function networkQuiet(quietMs = 800, maxMs = 40000) {
  const start = Date.now()
  let last = events.length
  let lastChange = Date.now()
  while (Date.now() - start < maxMs) {
    await new Promise((r) => setTimeout(r, 120))
    if (events.length !== last) {
      last = events.length
      lastChange = Date.now()
    }
    if (Date.now() - lastChange > quietMs) return true
  }
  return false
}

async function shot(name) {
  if (!shotsDir) return
  const r = await send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: false })
  fs.mkdirSync(shotsDir, { recursive: true })
  fs.writeFileSync(path.join(shotsDir, name), Buffer.from(r.data, 'base64'))
}

const out = { label, baseUrl, startedAt: new Date().toISOString() }

await connect(await getPageWsUrl())
await send('Page.enable')
await send('Network.enable')
await send('Runtime.enable')
await send('Log.enable')
await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false })
if (useSession) {
  await send('Page.addScriptToEvaluateOnNewDocument', {
    source: `try{localStorage.setItem('ah.session',JSON.stringify({username:'admin',name:'管理员',role:'admin',roleName:'管理员',at:Date.now()}))}catch(e){}`,
  })
}

// —— 1. 首屏：登录页 ——
const loginUrl = useSession ? `${baseUrl}/#/login` : `${baseUrl}/#/login?demo=admin&redirect=%2Fdashboard`
netReq.clear()
events.length = 0
consoleMsgs.length = 0
// 冷缓存 + 先回 about:blank，避免同文档 hash 跳转导致根本不发请求
await send('Network.setCacheDisabled', { cacheDisabled: true })
await send('Page.navigate', { url: 'about:blank' })
await new Promise((r) => setTimeout(r, 300))
await send('Page.navigate', { url: loginUrl })
await new Promise((r) => setTimeout(r, 400))
await networkQuiet(900, 45000)
await send('Network.setCacheDisabled', { cacheDisabled: false })

const pageInfo = await evaluate(
  `(() => {
  const nav = performance.getEntriesByType('navigation')[0]
  return {
    domInteractive: nav ? Math.round(nav.domInteractive) : null,
    loadEvent: nav ? Math.round(nav.loadEventEnd) : null,
    paints: performance.getEntriesByType('paint').map(p => ({ name: p.name, t: Math.round(p.startTime) })),
    appChildren: document.querySelector('#app')?.children.length ?? 0,
    hash: location.hash,
    title: document.title,
    bodyTextLen: (document.body.innerText || '').trim().length,
  }
})()`,
  false,
)

if (useSession) {
  // 产物构建：手动填演示账号登录
  await evaluate(`(async () => {
    const inputs = [...document.querySelectorAll('.login-form input')]
    if (inputs.length >= 2) {
      const setVal = (el, v) => { el.value = v; el.dispatchEvent(new Event('input', { bubbles: true })) }
      setVal(inputs[0], 'admin')
      setVal(inputs[1], '293930')
      document.querySelector('.login-btn')?.click()
    }
    const t0 = Date.now()
    while (Date.now() - t0 < 8000) {
      if (location.hash.includes('/dashboard')) return true
      await new Promise(r => setTimeout(r, 100))
    }
    return false
  })()`)
  await networkQuiet(700, 12000)
  // 产物构建里演示账号被禁用（ALLOW_DEMO=false），登录会失败 —— 直接用已注入的会话进看板
  const onBoard = await evaluate(`location.hash.includes('/dashboard')`, false)
  if (!onBoard) {
    await evaluate(`(async () => {
      location.hash = '#/dashboard'
      const t0 = Date.now()
      while (Date.now() - t0 < 8000) {
        if (document.querySelector('.ah-nav')) return true
        await new Promise(r => setTimeout(r, 80))
      }
      return false
    })()`)
    await networkQuiet(500, 8000)
  }
}

const reqs = [...netReq.values()]
  .filter((r) => r.transfer !== undefined || r.encoded !== undefined)
  .map((r) => ({
    url: r.url.replace(baseUrl, ''),
    type: r.type,
    status: r.status,
    mime: (r.mime || '').split(';')[0],
    transferKB: +(((r.transfer ?? r.encoded) || 0) / 1024).toFixed(1),
    cached: !!r.fromDiskCache,
  }))
const sum = (f) => +reqs.filter(f).reduce((a, b) => a + b.transferKB, 0).toFixed(1)

out.firstLoad = {
  url: loginUrl,
  requestCount: reqs.length,
  totalTransferKB: sum(() => true),
  jsTransferKB: sum((r) => /javascript|ecmascript/.test(r.mime)),
  cssTransferKB: sum((r) => r.mime === 'text/css'),
  imgTransferKB: sum((r) => /^image\//.test(r.mime)),
  docTransferKB: sum((r) => r.type === 'Document'),
  first15: reqs.slice(0, 15),
  page: pageInfo,
}

// —— 2. 切页耗时：点侧栏 3 个菜单（等到标题 + 正文真正渲染出来）——
const navResults = await evaluate(`(async () => {
  const wait = (ms) => new Promise(r => setTimeout(r, ms))
  const frames = () => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))
  const targets = [
    { sel: 'a[href="#/dashboard"]', title: '总览看板' },
    { sel: 'a[href="#/findings"]', title: '缺口账本' },
    { sel: 'a[href="#/dispatch"]', title: '派单与覆盖清单' },
  ]
  const results = []
  for (const t of targets) {
    const link = document.querySelector(t.sel)
    if (!link) { results.push({ title: t.title, ok: false, error: 'link not found' }); continue }
    const t0 = performance.now()
    link.click()
    let titleAt = null
    let ok = false
    const deadline = performance.now() + 8000
    while (performance.now() < deadline) {
      await frames()
      const head = document.querySelector('.ah-head .title')
      if (!titleAt && head && head.textContent.trim() === t.title) titleAt = performance.now() - t0
      // 标题对了 + 正文有内容（异步组件也渲染完）+ 连续两帧文本长度不变
      if (titleAt && document.querySelector('.ah-main')) {
        const len = (document.querySelector('.ah-main').innerText || '').trim().length
        await frames()
        const len2 = (document.querySelector('.ah-main').innerText || '').trim().length
        if (len > 150 && len === len2) { ok = true; break }
      }
    }
    await frames()
    const text = (document.querySelector('.ah-main')?.innerText || '').trim()
    results.push({
      title: t.title,
      ok,
      firstPaintMs: titleAt ? +titleAt.toFixed(0) : null,
      totalMs: +(performance.now() - t0).toFixed(0),
      textLen: text.length,
      hash: location.hash,
    })
  }
  return results
})()`)
out.nav = navResults

// —— 3. 三页截图 + 白屏检查 ——
const pages = [
  { sel: 'a[href="#/dashboard"]', title: '总览看板', file: '83-dashboard.png' },
  { sel: 'a[href="#/findings"]', title: '缺口账本', file: '83-findings.png' },
  { sel: 'a[href="#/dispatch"]', title: '派单与覆盖清单', file: '83-dispatch.png' },
]
out.pages = []
for (const p of pages) {
  await evaluate(`(async () => {
    const link = document.querySelector('${p.sel}')
    if (link) link.click()
    const t0 = Date.now()
    while (Date.now() - t0 < 8000) {
      const head = document.querySelector('.ah-head .title')
      if (head && head.textContent.trim() === '${p.title}') break
      await new Promise(r => setTimeout(r, 80))
    }
    await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))
    await new Promise(r => setTimeout(r, 500))
    return true
  })()`)
  const info = await evaluate(
    `(() => {
    const main = document.querySelector('.ah-main')
    const text = (main?.innerText || '').trim()
    return { title: document.querySelector('.ah-head .title')?.textContent.trim() || '', textLen: text.length, nodes: main ? main.querySelectorAll('*').length : 0, hash: location.hash }
  })()`,
    false,
  )
  out.pages.push({ ...p, ...info })
  await shot(p.file)
}

// —— 4. 全路由巡检（白屏 / 渲染报错）——
if (crawl) {
  const routes = [
    ['/start', '开始使用'], ['/my-tasks', '我的待办'], ['/dashboard', '总览看板'], ['/projects', '项目与候选版本'],
    ['/baseline', '形态基线'], ['/deploy', '部署与入口'], ['/matrix', '能力矩阵'], ['/tasks', '任务库与执行'],
    ['/dispatch', '派单与覆盖清单'], ['/findings', '缺口账本'], ['/role-matrix', '角色能力矩阵'],
    ['/role-tasks', '角色任务矩阵'], ['/intake', '测试资料与证据'], ['/standards', '标准包与条款'],
    ['/binding', '项目绑定与裁剪'], ['/gates', '门禁与验收计划'], ['/waivers', '豁免管理'],
    ['/signatures', '签字与快照'], ['/deliverables', '交付物'], ['/submissions', '三方提交'],
    ['/audit', '审计日志'], ['/report', '一页纸报告'], ['/acceptance-letter', '验收单'],
    ['/rectify-notice', '整改通知单'], ['/notifications', '消息中心'], ['/glossary', '术语与编码'],
    ['/settings', '设置与权限'], ['/403', '无权访问'], ['/not-a-page', '页面不存在'],
  ]
  out.crawl = []
  for (const [p, title] of routes) {
    consoleMsgs.length = 0
    await evaluate(`(async () => {
      location.hash = '#${p}'
      await new Promise(r => setTimeout(r, 50))
      return true
    })()`)
    await evaluate(`(async () => {
      const t0 = Date.now()
      while (Date.now() - t0 < 6000) {
        const head = document.querySelector('.ah-head .title') || document.querySelector('.ah-main .title')
        if (head && head.textContent.trim() === '${title}') break
        await new Promise(r => setTimeout(r, 80))
      }
      await new Promise(r => setTimeout(r, 500))
      return true
    })()`)
    const info = await evaluate(
      `(() => {
      const main = document.querySelector('.ah-main') || document.querySelector('#app')
      const text = (main?.innerText || '').trim()
      return { textLen: text.length, nodes: main ? main.querySelectorAll('*').length : 0,
               title: document.querySelector('.ah-head .title')?.textContent.trim() || '',
               unresolved: [...document.querySelectorAll('*')].filter(el => /^el-/.test(el.tagName.toLowerCase())).map(el => el.tagName.toLowerCase()).slice(0, 8) }
    })()`,
      false,
    )
    const issues = [...new Set(consoleMsgs.filter((m) => /Failed to resolve component|resolve component|TypeError|is not a function/i.test(m.text)).map((m) => m.text.slice(0, 160)))]
    out.crawl.push({ path: p, expect: title, ...info, issues })
  }
}

out.consoleIssues = [...new Map(consoleMsgs.map((m) => [m.text.slice(0, 200), m])).values()].slice(0, 40)
out.finishedAt = new Date().toISOString()
console.log(JSON.stringify(out, null, 2))
ws.close()
