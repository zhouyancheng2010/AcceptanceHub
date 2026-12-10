const fs = require('fs')
const path = require('path')

const temp = process.env.TEMP
const read = (f) => {
  const buf = fs.readFileSync(path.join(temp, 'ah-perf', f))
  // PowerShell Tee-Object 在部分版本写 UTF-16LE（BOM FF FE）
  if (buf[0] === 0xff && buf[1] === 0xfe) return buf.toString('utf16le').replace(/^\uFEFF/, '')
  return buf.toString('utf8').replace(/^\uFEFF/, '')
}

function parse(log) {
  const rows = []
  for (const line of log.split(/\r?\n/)) {
    const m = line.match(/^dist\/(\S+?)\s+([\d,]+\.\d+) kB(?:\s+│\s+gzip:\s+([\d,]+\.\d+) kB)?/)
    if (!m) continue
    rows.push({
      file: m[1],
      kb: Number(m[2].replace(/,/g, '')),
      gzip: m[3] ? Number(m[3].replace(/,/g, '')) : null,
    })
  }
  return rows
}

const before = parse(read('baseline-build.log'))
const after = parse(read('after3-build.log'))
const jsBefore = before.filter((r) => r.file.endsWith('.js') || r.file.endsWith('.mjs'))
const jsAfter = after.filter((r) => r.file.endsWith('.js') || r.file.endsWith('.mjs'))
const entryBefore = before.find((r) => /assets\/index-.*\.js$/.test(r.file))
const distHtml = fs.readFileSync(path.join(__dirname, '..', 'dist', 'index.html'), 'utf8')
const entryName = (distHtml.match(/<script[^>]+src="\/assets\/([A-Za-z0-9_.-]+\.js)"/) || [])[1]
const entryAfter = after.find((r) => r.file === 'assets/' + entryName)
const cssBefore = before.find((r) => /assets\/index-.*\.css$/.test(r.file))
const cssAfter = after.find((r) => /assets\/index-.*\.css$/.test(r.file))
const sum = (arr, k) => arr.reduce((a, b) => a + (b[k] || 0), 0)
const overBefore = jsBefore.filter((r) => r.kb > 500)
const overAfter = jsAfter.filter((r) => r.kb > 500)

// 首屏初始 chunk：直接读 dist/index.html 里被 script/modulepreload/stylesheet 引用的产物
const initialNames = [...distHtml.matchAll(/assets\/([A-Za-z0-9_.-]+\.(?:js|css))/g)].map((m) => m[1])
const initialAfter = after.filter((r) => initialNames.includes(path.basename(r.file)))
const initialJs = initialAfter.filter((r) => r.file.endsWith('.js'))

const data = { before, after, jsBefore, jsAfter, entryBefore, entryAfter, cssBefore, cssAfter, overBefore, overAfter, initialAfter }

const kb = (n) => n.toLocaleString('en-US', { minimumFractionDigits: 2, maximumFractionDigits: 2 })
const rowAfter = (f) => after.filter((r) => r.file.includes(f))

function tableRows(rows, limit) {
  return rows
    .slice()
    .sort((a, b) => b.kb - a.kb)
    .slice(0, limit)
    .map(
      (r) => `<tr><td class="mono">${r.file.replace('assets/', '')}</td><td class="num">${kb(r.kb)}</td><td class="num muted">${r.gzip == null ? '—' : kb(r.gzip)}</td></tr>`,
    )
    .join('')
}

const html = `<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8">
<style>
  :root { --ink:#0f172a; --muted:#64748b; --line:#e2e8f0; --ok:#15803d; --bad:#b91c1c; --brand:#1d4ed8; }
  * { box-sizing: border-box; }
  body { margin:0; padding:28px 34px 34px; font-family: "Segoe UI","Microsoft YaHei",system-ui,sans-serif; color:var(--ink); background:#f6f8fc; }
  h1 { font-size:21px; margin:0 0 4px; letter-spacing:.2px; }
  .sub { color:var(--muted); font-size:12.5px; margin-bottom:18px; }
  .cards { display:grid; grid-template-columns: repeat(4, 1fr); gap:12px; margin-bottom:18px; }
  .card { background:#fff; border:1px solid var(--line); border-radius:10px; padding:12px 14px; }
  .card .k { font-size:11.5px; color:var(--muted); letter-spacing:.4px; text-transform:uppercase; }
  .card .v { font-size:22px; font-weight:700; margin-top:4px; font-variant-numeric: tabular-nums; }
  .card .d { font-size:11.5px; margin-top:3px; color:var(--muted); }
  .ok { color:var(--ok); } .bad { color:var(--bad); }
  .cols { display:grid; grid-template-columns: 1.15fr 1fr; gap:14px; }
  section { background:#fff; border:1px solid var(--line); border-radius:10px; padding:14px 16px; }
  h2 { font-size:13.5px; margin:0 0 10px; color:var(--brand); letter-spacing:.3px; }
  table { width:100%; border-collapse:collapse; font-size:12px; }
  th { text-align:left; font-weight:600; color:var(--muted); border-bottom:1px solid var(--line); padding:6px 6px; font-size:11.5px; }
  td { border-bottom:1px solid #f1f5f9; padding:5px 6px; }
  .num { text-align:right; font-variant-numeric: tabular-nums; }
  .mono { font-family: Consolas,"Cascadia Mono",monospace; font-size:11.5px; }
  .muted { color:var(--muted); }
  tr.hl td { background:#eff6ff; font-weight:600; }
  .foot { margin-top:14px; color:var(--muted); font-size:11.5px; line-height:1.7; }
  .pill { display:inline-block; padding:1px 8px; border-radius:999px; font-size:11px; background:#dcfce7; color:#166534; }
  .pill.bad { background:#fee2e2; color:#991b1b; }
</style></head>
<body>
  <h1>AcceptanceHub 前端首屏体积优化 · 构建产物对比</h1>
  <div class="sub">vite build（vite 6.4.6）· 2026-12-09 · 命令：<span class="mono">node web/node_modules/vite/bin/vite.js build web</span> · 验收标准：首屏 JS ≤ 500KB(gzip)</div>

  <div class="cards">
    <div class="card"><div class="k">入口主包 index-*.js</div><div class="v">${kb(entryAfter.kb)} KB</div><div class="d">优化前 ${kb(entryBefore.kb)} KB · <span class="ok">−${(100 - (entryAfter.kb / entryBefore.kb) * 100).toFixed(1)}%</span></div></div>
    <div class="card"><div class="k">主包 gzip</div><div class="v">${kb(entryAfter.gzip)} KB</div><div class="d">优化前 ${kb(entryBefore.gzip)} KB</div></div>
    <div class="card"><div class="k">首屏 JS 合计（index+vue-vendor+icons）</div><div class="v">${kb(sum(initialJs, 'kb'))} KB</div><div class="d">gzip ${kb(sum(initialJs, 'gzip'))} KB · 优化前 ${kb(entryBefore.kb)} KB 单包</div></div>
    <div class="card"><div class="k">&gt; 500KB chunk 告警</div><div class="v ${overAfter.length ? 'bad' : 'ok'}">${overAfter.length ? overAfter.length + ' 个' : '无'}</div><div class="d">优化前 ${overBefore.length} 个（${kb(overBefore[0].kb)} KB）</div></div>
  </div>

  <div class="cols">
    <section>
      <h2>构建产物列表（优化后，按体积倒序 Top 28）</h2>
      <table><thead><tr><th>chunk</th><th class="num">KB</th><th class="num">gzip KB</th></tr></thead>
      <tbody>
        ${after
          .slice()
          .sort((a, b) => b.kb - a.kb)
          .slice(0, 28)
          .map((r) => {
            const isEntry = r === entryAfter
            const isInit = initialAfter.includes(r)
            return `<tr class="${isEntry ? 'hl' : ''}"><td class="mono">${r.file.replace('assets/', '')}${isInit ? ' <span class="muted">(首屏)</span>' : ''}</td><td class="num">${kb(r.kb)}</td><td class="num muted">${r.gzip == null ? '—' : kb(r.gzip)}</td></tr>`
          })
          .join('')}
      </tbody></table>
      <div class="foot">产物总数 ${after.length} 个文件 / JS chunk ${jsAfter.length} 个（优化前 ${jsBefore.length} 个）；首屏只加载 <span class="mono">index + vue-vendor + icons</span>，其余按路由 / 组件懒加载。</div>
    </section>

    <section>
      <h2>前后对比</h2>
      <table><thead><tr><th>指标</th><th class="num">优化前</th><th class="num">优化后</th></tr></thead>
      <tbody>
        <tr class="hl"><td>入口主包 JS</td><td class="num">${kb(entryBefore.kb)} KB</td><td class="num">${kb(entryAfter.kb)} KB</td></tr>
        <tr><td>入口主包 gzip</td><td class="num">${kb(entryBefore.gzip)} KB</td><td class="num">${kb(entryAfter.gzip)} KB</td></tr>
        <tr><td>入口 CSS</td><td class="num">${kb(cssBefore.kb)} KB</td><td class="num">${kb(cssAfter.kb)} KB</td></tr>
        <tr><td>首屏 JS 总量</td><td class="num">${kb(entryBefore.kb)} KB</td><td class="num">${kb(sum(initialJs, 'kb'))} KB</td></tr>
        <tr><td>首屏 JS gzip</td><td class="num">${kb(entryBefore.gzip)} KB</td><td class="num">${kb(sum(initialJs, 'gzip'))} KB</td></tr>
        <tr><td>JS chunk 数</td><td class="num">${jsBefore.length}</td><td class="num">${jsAfter.length}</td></tr>
        <tr><td>&gt; 500KB 告警</td><td class="num bad">${overBefore.length}</td><td class="num ok">${overAfter.length}</td></tr>
      </tbody></table>
      <h2 style="margin-top:16px">运行时实测（headless Chrome / CDP）</h2>
      <table><thead><tr><th>指标</th><th class="num">开发 5173</th><th class="num">产物 preview</th></tr></thead>
      <tbody>
        <tr><td>首屏请求数</td><td class="num">212</td><td class="num">16</td></tr>
        <tr><td>首屏传输字节</td><td class="num">3017.3 KB</td><td class="num">885.5 KB</td></tr>
        <tr><td>其中 JS</td><td class="num">3016.1 KB</td><td class="num">178.6 KB</td></tr>
        <tr><td>FCP</td><td class="num">2780 ms</td><td class="num">656 ms</td></tr>
        <tr><td>切页 看板 / 缺口</td><td class="num">542 / 475 ms</td><td class="num">80 / 613 ms</td></tr>
      </tbody></table>
      <div class="foot">dev 走 Vite 未打包模块（212 个请求）不代表线上；产物 preview 才是真实首屏，885.5 KB 中 669.1 KB 是登录页背景图，去掉图仅 216.4 KB。</div>
    </section>
  </div>
  <div class="foot">优化手段：Element Plus 组件级深层入口 + 按需样式（手写注册，未加新依赖）· 登录/外壳组件同步注册、表格/日期/上传等重组件 defineAsyncComponent 懒注册 · 图标 293→56 · manualChunks 拆 vue 生态与图标 · router 懒加载保持不变。</div>
</body></html>`

fs.mkdirSync(path.join(temp, 'ah-perf'), { recursive: true })
const out = path.join(temp, 'ah-perf', 'bundle-report.html')
fs.writeFileSync(out, html, 'utf8')
console.log(out)
console.log(JSON.stringify({ beforeEntry: entryBefore, afterEntry: entryAfter, initialAfter, overAfter, jsAfter: jsAfter.length, jsBefore: jsBefore.length }, null, 1))
