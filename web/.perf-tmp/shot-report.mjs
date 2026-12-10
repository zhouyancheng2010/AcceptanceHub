import fs from 'node:fs'
import path from 'node:path'
import { pathToFileURL } from 'node:url'

const file = process.argv[2]
const outFile = process.argv[3]
const list = await (await fetch('http://127.0.0.1:9333/json/list')).json()
const page = list.find((t) => t.type === 'page')
const ws = new WebSocket(page.webSocketDebuggerUrl)
let id = 0
const pending = new Map()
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
    if (m.error) p.rej(new Error(JSON.stringify(m.error)))
    else p.res(m.result)
  }
}
await new Promise((r, j) => { ws.onopen = r; ws.onerror = j })
await send('Page.enable')
await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1100, deviceScaleFactor: 1, mobile: false })
await send('Page.navigate', { url: pathToFileURL(file).href })
await new Promise((r) => setTimeout(r, 1200))
const size = await send('Runtime.evaluate', {
  expression: '({h: document.documentElement.scrollHeight, w: document.documentElement.scrollWidth})',
  returnByValue: true,
})
const h = Math.min(4000, Math.max(900, size.result.value.h + 20))
await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: h, deviceScaleFactor: 1, mobile: false })
await new Promise((r) => setTimeout(r, 400))
const shot = await send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: true })
fs.mkdirSync(path.dirname(outFile), { recursive: true })
fs.writeFileSync(outFile, Buffer.from(shot.data, 'base64'))
console.log(JSON.stringify({ out: outFile, height: h, bytes: fs.statSync(outFile).size }))
ws.close()
