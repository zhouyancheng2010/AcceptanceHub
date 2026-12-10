// 极简 CSV 读写（不引第三方库）。用于条款批量导入/导出。
const BOM = '\ufeff'

export function toCsv(rows, columns) {
  const header = columns.map((c) => esc(c.label)).join(',')
  const body = rows
    .map((r) => columns.map((c) => esc(r[c.key] ?? '')).join(','))
    .join('\r\n')
  return BOM + header + '\r\n' + body + '\r\n'
}

function esc(v) {
  const s = String(v ?? '')
  return /[",\r\n]/.test(s) ? '"' + s.replace(/"/g, '""') + '"' : s
}

/** 解析 CSV，返回对象数组（按首行表头） */
export function parseCsv(text) {
  const src = text.replace(/^\ufeff/, '')
  const rows = []
  let row = []
  let cur = ''
  let inQ = false
  for (let i = 0; i < src.length; i++) {
    const ch = src[i]
    if (inQ) {
      if (ch === '"') {
        if (src[i + 1] === '"') {
          cur += '"'
          i++
        } else inQ = false
      } else cur += ch
    } else if (ch === '"') inQ = true
    else if (ch === ',') {
      row.push(cur)
      cur = ''
    } else if (ch === '\n') {
      row.push(cur)
      rows.push(row)
      row = []
      cur = ''
    } else if (ch !== '\r') cur += ch
  }
  if (cur !== '' || row.length) {
    row.push(cur)
    rows.push(row)
  }
  if (!rows.length) return []
  const header = rows.shift().map((h) => h.trim())
  return rows
    .filter((r) => r.some((c) => String(c).trim() !== ''))
    .map((r) => {
      const o = {}
      header.forEach((h, i) => (o[h] = (r[i] ?? '').trim()))
      return o
    })
}

export function downloadText(text, filename, mime = 'text/csv;charset=utf-8') {
  const blob = new Blob([text], { type: mime })
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = filename
  document.body.appendChild(a)
  a.click()
  a.remove()
  setTimeout(() => URL.revokeObjectURL(url), 2000)
}
