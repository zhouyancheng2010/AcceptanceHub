const fs = require('fs')
const path = require('path')
const icons = Object.keys(require('../node_modules/@element-plus/icons-vue/dist/index.cjs'))
function walk(d) {
  let r = []
  for (const f of fs.readdirSync(d, { withFileTypes: true })) {
    const p = path.join(d, f.name)
    if (f.isDirectory()) r = r.concat(walk(p))
    else if (/\.(vue|js)$/.test(f.name)) r.push(p)
  }
  return r
}
const files = walk(path.join(__dirname, '..', 'src'))
const hits = new Map()
for (const f of files) {
  const s = fs.readFileSync(f, 'utf8')
  for (const n of icons) {
    const re = new RegExp('<' + n + '[\\s/>]|["\']' + n + '["\']|:icon="' + n + '"|:is="' + n + '"')
    if (re.test(s)) {
      if (!hits.has(n)) hits.set(n, [])
      hits.get(n).push(path.basename(f))
    }
  }
}
console.log('total icons', icons.length, 'used', hits.size)
console.log([...hits.keys()].sort().join(', '))
for (const [k, v] of hits) console.log(k, '=>', v.join('|'))

// dynamic usages
console.log('--- dynamic refs ---')
for (const f of files) {
  const s = fs.readFileSync(f, 'utf8')
  const m = [...s.matchAll(/:is="([^"]+)"|icon:\s*['"]([A-Za-z]+)['"]|icon="([A-Za-z]+)"|:icon="([^"{}]+)"/g)].map((x) => x[0])
  if (m.length) console.log(path.relative(process.cwd(), f), JSON.stringify([...new Set(m)]))
}
