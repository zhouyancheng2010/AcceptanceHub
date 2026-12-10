const fs = require('fs')
const path = require('path')

function walk(d) {
  let r = []
  for (const f of fs.readdirSync(d, { withFileTypes: true })) {
    const p = path.join(d, f.name)
    if (f.isDirectory()) r = r.concat(walk(p))
    else if (/\.(vue|js)$/.test(f.name)) r.push(p)
  }
  return r
}

const src = path.join(__dirname, '..', 'src')
const files = walk(src)
const elTags = new Map()
for (const f of files) {
  const s = fs.readFileSync(f, 'utf8')
  for (const m of s.matchAll(/<el-([a-z0-9-]+)/g)) {
    const t = m[1]
    if (!elTags.has(t)) elTags.set(t, new Set())
    elTags.get(t).add(path.basename(f))
  }
}
console.log('=== el- tags (' + elTags.size + ') ===')
for (const k of [...elTags.keys()].sort()) console.log(k)

const icons = Object.keys(require('../node_modules/@element-plus/icons-vue/dist/index.cjs'))
const hits = new Map()
for (const f of files) {
  const s = fs.readFileSync(f, 'utf8')
  for (const n of icons) {
    const re = new RegExp('<' + n + '[\\s/>]|["\']' + n + '["\']|:icon="' + n + '"|:is="' + n + '"')
    if (re.test(s)) {
      if (!hits.has(n)) hits.set(n, new Set())
      hits.get(n).add(path.basename(f))
    }
  }
}
console.log('=== icons (' + hits.size + ') ===')
console.log([...hits.keys()].sort().join(', '))
console.log('=== icons-per-file ===')
for (const [k, v] of [...hits].sort()) console.log(k, '=>', [...v].join('|'))
console.log('=== v- directives ===')
for (const f of files) {
  const s = fs.readFileSync(f, 'utf8')
  const m = [...s.matchAll(/v-([a-z-]+)=?/g)].map((x) => x[1])
  const uniq = [...new Set(m)].filter((x) => !['if', 'else', 'else-if', 'for', 'show', 'model', 'bind', 'on', 'slot', 'html', 'text', 'once', 'memo', 'pre', 'cloak'].includes(x))
  if (uniq.length) console.log(path.basename(f), uniq.join(','))
}
