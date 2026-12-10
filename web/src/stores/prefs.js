// 用户偏好：门槛、收藏、最近访问（持久化，跨会话保留）
import { computed, reactive } from 'vue'

const KEY = 'ah.prefs.v1'

const DEFAULT = {
  // 门槛（可配置：不同客户/合同要求不同）
  evidenceRate: 95, // 证据完整率 %，签字前置
  p0Cap: 15, // 单项目 P0 上限（超出只提示，不强制降级）
  waiverWarnDays: 30, // 豁免到期预警天数
  idleMinutes: 30, // 会话闲置登出
  // 收藏与最近访问
  favorites: [], // [{path, label, at}]
  recents: [], // [{path, label, at}]
}

function load() {
  try {
    const raw = localStorage.getItem(KEY)
    if (!raw) return JSON.parse(JSON.stringify(DEFAULT))
    return { ...JSON.parse(JSON.stringify(DEFAULT)), ...JSON.parse(raw) }
  } catch {
    return JSON.parse(JSON.stringify(DEFAULT))
  }
}

export const prefs = reactive(load())

export function savePrefs() {
  localStorage.setItem(KEY, JSON.stringify({ ...prefs }))
}

export function setThreshold(key, value) {
  prefs[key] = value
  savePrefs()
}

// ---------------- 收藏 ----------------
export function isFavorite(path) {
  return prefs.favorites.some((f) => f.path === path)
}

export function toggleFavorite(path, label) {
  const i = prefs.favorites.findIndex((f) => f.path === path)
  if (i >= 0) prefs.favorites.splice(i, 1)
  else prefs.favorites.unshift({ path, label, at: new Date().toISOString() })
  savePrefs()
  return i < 0
}

// ---------------- 最近访问 ----------------
const MAX_RECENT = 6
export function pushRecent(path, label) {
  if (!path || path === '/login') return
  const i = prefs.recents.findIndex((r) => r.path === path)
  if (i >= 0) prefs.recents.splice(i, 1)
  prefs.recents.unshift({ path, label, at: new Date().toISOString() })
  if (prefs.recents.length > MAX_RECENT) prefs.recents.length = MAX_RECENT
  savePrefs()
}

// ---------------- 派生 ----------------
export const evidenceRateGate = computed(() => prefs.evidenceRate / 100)
export const waiverWarnDays = computed(() => prefs.waiverWarnDays)

// ---------------- 快捷键表（同时用于帮助面板） ----------------
export const SHORTCUTS = [
  { keys: 'Ctrl / ⌘ + K', desc: '打开命令面板（快速跳页）' },
  { keys: 'g 然后 s', desc: '去「开始使用」' },
  { keys: 'g 然后 t', desc: '去「我的待办」' },
  { keys: 'g 然后 f', desc: '去「缺口账本」' },
  { keys: 'g 然后 d', desc: '去「派单与覆盖」' },
  { keys: '?', desc: '显示本快捷键表' },
  { keys: 'Esc', desc: '关闭弹窗 / 抽屉' },
]
