const fs = require('fs')
const file = process.argv[2]
const raw = fs.readFileSync(file, 'utf8').replace(/^\uFEFF/, '')
const j = JSON.parse(raw)
const f = j.firstLoad
console.log('label=' + j.label, 'url=' + f.url)
console.log(
  `requests=${f.requestCount} totalKB=${f.totalTransferKB} jsKB=${f.jsTransferKB} cssKB=${f.cssTransferKB} imgKB=${f.imgTransferKB}`,
)
console.log('page=' + JSON.stringify(f.page))
console.log('--- first15 ---')
for (const r of f.first15) console.log(`${r.transferKB}\tKB\t${r.status}\t${r.type}\t${r.url}`)
console.log('--- nav ---')
for (const n of j.nav || []) console.log(JSON.stringify(n))
console.log('--- pages ---')
for (const p of j.pages || []) console.log(JSON.stringify(p))
if (j.crawl) {
  console.log('--- crawl ---')
  for (const c of j.crawl) if (!c.issues?.length || c.textLen < 100) console.log(JSON.stringify(c))
  console.log('crawl routes=' + j.crawl.length + ' bad=' + j.crawl.filter((c) => c.textLen < 100 || (c.issues || []).length).length)
}
console.log('--- consoleIssues ---')
for (const m of j.consoleIssues || []) console.log(m.kind + ': ' + m.text.slice(0, 200))
