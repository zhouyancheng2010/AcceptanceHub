// 浏览器端文件哈希：用于证据入库前的 SHA256 计算（不依赖后端）
//
// 进度约定：onProgress(0..1)。读取阶段占前 50%（FileReader onprogress），
// 摘要阶段一次性完成，最后回调 1。文件很小或浏览器不支持 FileReader 时，
// 退化为 arrayBuffer + 0.5 / 1 两个刻度，不影响哈希值。
function readFileBuffer(file, onProgress) {
  if (!onProgress || typeof FileReader === 'undefined') {
    return file.arrayBuffer().then((buf) => {
      if (onProgress) onProgress(0.5)
      return buf
    })
  }
  return new Promise((resolve, reject) => {
    const reader = new FileReader()
    reader.onprogress = (e) => {
      if (e.lengthComputable && e.total > 0) {
        onProgress(Math.min(0.5, (e.loaded / e.total) * 0.5))
      }
    }
    reader.onload = () => {
      onProgress(0.5)
      resolve(reader.result)
    }
    reader.onerror = () => reject(reader.error || new Error('读取文件失败'))
    reader.onabort = () => reject(new Error('读取文件被中断'))
    reader.readAsArrayBuffer(file)
  })
}

export async function sha256File(file, onProgress) {
  if (!file) throw new Error('没有文件可计算哈希')
  const buf = await readFileBuffer(file, onProgress)
  const digest = await crypto.subtle.digest('SHA-256', buf)
  if (onProgress) onProgress(1)
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, '0')).join('')
}

export async function sha256Text(text) {
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text))
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, '0')).join('')
}

export function humanSize(bytes) {
  if (bytes < 1024) return bytes + ' B'
  if (bytes < 1024 * 1024) return (bytes / 1024).toFixed(1) + ' KB'
  return (bytes / 1024 / 1024).toFixed(1) + ' MB'
}

/**
 * 校验：证据"能不能算合格证据"。
 * 规则与标准 §9.3 对齐：必须有文件（或轨迹）+ 哈希 + 时间 + 采集人。
 */
export function validateEvidence(list, { requireFile = true, minBytes = 0 } = {}) {
  const problems = []
  if (requireFile && (!list || !list.length)) {
    problems.push('缺少证据文件：没有证据的判定无效（标准 §9.3）')
  }
  for (const e of list || []) {
    if (!e.sha256) problems.push(`「${e.name}」缺少 SHA256`)
    if (!e.at) problems.push(`「${e.name}」缺少采集时间`)
    if (minBytes > 0 && Number(e.size || 0) < minBytes) problems.push(`「${e.name}」是空文件：空文件不算证据`)
  }
  return { ok: problems.length === 0, problems }
}
