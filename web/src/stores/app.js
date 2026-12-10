// 全局应用状态：项目上下文、术语编码显示、消息通知、操作审计
import { computed, reactive } from 'vue'
import { session } from '@/auth/session'

const seedNotifications = [
  { id: 'N-001', type: 'danger', title: 'F-0004 消息中心缺口已分派给开发', detail: '候选 1.0.1 · 请 3 日内提交修复证据', at: '2026-12-08 16:25', read: false, to: '/findings' },
  { id: 'N-002', type: 'warning', title: '豁免 W-0001 将于 23 天后到期', detail: '中文路径服务注册 · 到期未复审将自动阻断', at: '2026-12-08 09:30', read: false, to: '/waivers' },
  { id: 'N-003', type: 'success', title: '候选 1.0.1 已冻结', detail: '补「下一组 / 不遮罩」后重新构建', at: '2026-12-08 15:20', read: false, to: '/projects' },
  { id: 'N-004', type: 'info', title: 'BSL-017 派单未回填', detail: '运行探测未执行，报告将标注「未验证」', at: '2026-12-08 15:40', read: true, to: '/dispatch' },
]

const seedAudit = [
  { at: '2026-12-08 17:02', actor: '我', role: '验收方', action: '导出', target: '验收包 (草案)', detail: 'report.html + 缺口清单 + manifest' },
  { at: '2026-12-08 16:48', actor: '黑盒AI', role: '黑盒', action: '新增缺口', target: 'F-0013', detail: '状态不可区分' },
  { at: '2026-12-08 16:25', actor: '我', role: '验收方', action: '未通过', target: 'GATE-02', detail: 'P0 未清零' },
]

const AUDIT_KEY = 'ah.audit.v1'

function loadAudit() {
  try {
    return JSON.parse(localStorage.getItem(AUDIT_KEY) || '[]')
  } catch {
    return []
  }
}

export const app = reactive({
  project: 'ENG',
  showCodes: true,
  // 角色预览：管理员可临时"以某角色查看"，不改变真实身份，仅影响视图与写权限
  previewRole: '',
  notifications: [...seedNotifications],
  audit: (() => {
    const saved = loadAudit()
    return saved.length ? saved : [...seedAudit]
  })(),
})

/** 当前生效角色：预览优先（仅 admin 可用预览） */
export const effectiveRole = computed(() => {
  if (app.previewRole && session.user?.role === 'admin') return app.previewRole
  return session.user?.role || ''
})

export const canWrite = computed(() => !!session.user && effectiveRole.value !== 'client')
export const isClient = computed(() => effectiveRole.value === 'client')

/** 是否正在预览（用于顶部提示条） */
export const isPreviewing = computed(() => !!app.previewRole && session.user?.role === 'admin')
export const unread = computed(() => app.notifications.filter((n) => !n.read).length)

export function notify(title, type = 'info', detail = '', to = '') {
  const now = new Date()
  const at = `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, '0')}-${String(now.getDate()).padStart(2, '0')} ${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}`
  app.notifications.unshift({
    id: 'N-' + Math.random().toString(36).slice(2, 8).toUpperCase(),
    type, title, detail, at, read: false, to,
  })
}

export function markAllRead() {
  app.notifications.forEach((n) => (n.read = true))
}

export function persistAudit() {
  try {
    localStorage.setItem(AUDIT_KEY, JSON.stringify(app.audit || []))
  } catch {}
}

export function logAudit(action, target, detail = '') {
  const now = new Date()
  const at = `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, '0')}-${String(now.getDate()).padStart(2, '0')} ${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}`
  app.audit.unshift({
    at,
    actor: session.user?.name || '匿名',
    role: session.user?.roleName || '—',
    action, target, detail,
  })
  persistAudit()
}
