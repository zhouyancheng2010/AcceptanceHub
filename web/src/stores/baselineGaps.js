// 形态基线缺口：把"基线缺失"落成真实记录（持久化），而不是页内演示
import { computed, reactive } from 'vue'

const KEY = 'ah.baselineGaps.v1'

function load() {
  try {
    const raw = localStorage.getItem(KEY)
    const arr = raw ? JSON.parse(raw) : []
    return Array.isArray(arr) ? arr : []
  } catch {
    return []
  }
}

export const baselineGaps = reactive({ list: load() })

export function persistBaselineGaps() {
  try {
    localStorage.setItem(KEY, JSON.stringify(baselineGaps.list))
  } catch {}
}

function now() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

/**
 * @param {{itemId:string, itemName:string, why:string, judge:string, reason:string, projectId?:string, form?:string, level?:string}} g
 */
export function addBaselineGap(g) {
  const problems = []
  if (!g.itemId) problems.push('缺基线项 ID')
  if (!g.reason || String(g.reason).trim().length < 2) problems.push('理由至少 2 个字')
  if (problems.length) return { ok: false, problems }
  if (baselineGaps.list.some((x) => x.itemId === g.itemId && x.projectId === (g.projectId || ''))) {
    return { ok: false, problems: ['该项已登记过'] }
  }
  const rec = {
    id: 'BG-' + Date.now().toString(36).slice(-5).toUpperCase(),
    itemId: g.itemId,
    itemName: g.itemName || '',
    level: g.level || '',
    why: g.why || '',
    judge: g.judge || '',
    reason: String(g.reason).trim(),
    projectId: g.projectId || '',
    form: g.form || '',
    status: '待处理',
    at: now(),
  }
  baselineGaps.list.push(rec)
  persistBaselineGaps()
  return { ok: true, record: rec }
}

export function removeBaselineGap(id) {
  const i = baselineGaps.list.findIndex((x) => x.id === id)
  if (i >= 0) {
    baselineGaps.list.splice(i, 1)
    persistBaselineGaps()
    return true
  }
  return false
}

export function closeBaselineGap(id) {
  const g = baselineGaps.list.find((x) => x.id === id)
  if (!g) return false
  g.status = '已修复'
  g.closedAt = now()
  persistBaselineGaps()
  return true
}

export const baselineGapStats = computed(() => ({
  total: baselineGaps.list.length,
  open: baselineGaps.list.filter((x) => x.status !== '已修复').length,
  closed: baselineGaps.list.filter((x) => x.status === '已修复').length,
}))

export function gapFor(itemId, projectId = '') {
  return baselineGaps.list.find((x) => x.itemId === itemId && x.projectId === projectId) || null
}
