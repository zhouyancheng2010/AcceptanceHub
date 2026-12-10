const list = await (await fetch('http://127.0.0.1:9222/json/list')).json()
console.log('targets:', list.map((t) => ({ type: t.type, url: t.url, ws: !!t.webSocketDebuggerUrl, id: t.id })))
const page = list.find((t) => t.type === 'page')
const ws = new WebSocket(page.webSocketDebuggerUrl)
let id = 0
const pending = new Map()
const methods = new Map()
const errs = []
const send = (method, params = {}) =>
  new Promise((res, rej) => {
    const mid = ++id
    pending.set(mid, { res, rej })
    ws.send(JSON.stringify({ id: mid, method, params }))
  })
ws.onmessage = (ev) => {
  const m = JSON.parse(ev.data)
  if (m.id && pending.has(m.id)) {
    const p = pending.get(m.id)
    pending.delete(m.id)
    if (m.error) { errs.push([m.id, m.error]); p.rej(new Error(JSON.stringify(m.error))) } else p.res(m.result)
  } else if (m.method) {
    methods.set(m.method, (methods.get(m.method) || 0) + 1)
  }
}
await new Promise((r, j) => { ws.onopen = r; ws.onerror = j })
console.log('Page.enable', await send('Page.enable').catch((e) => String(e)))
console.log('Network.enable', await send('Network.enable').catch((e) => String(e)))
console.log('Runtime.enable', await send('Runtime.enable').catch((e) => String(e)))
console.log('navigate', await send('Page.navigate', { url: 'http://127.0.0.1:4173/#/login' }).catch((e) => String(e)))
await new Promise((r) => setTimeout(r, 6000))
const ev = await send('Runtime.evaluate', { expression: 'location.href + " | " + document.title + " | app=" + document.querySelector("#app")?.children.length + " | htmlLen=" + document.body.innerHTML.length', returnByValue: true })
console.log('page state:', ev.result.value)
console.log('methods:', [...methods.entries()])
console.log('errors:', errs)
ws.close()
