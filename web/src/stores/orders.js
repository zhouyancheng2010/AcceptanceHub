/**
 * 工单工作台数据层（后端 API 版）。
 *
 * 数据源：GET /api/v1/orders（游标分页） + 工单动作 POST /api/v1/orders/{id}/{ack|submit|verify|reopen}
 * 降级：启动时 probe() 失败 → offline=true，只用内置示例 web/src/data/work-orders.json 展示，
 *       所有写操作直接返回 {ok:false,kind:'offline'}，不做本地状态机，也不落 localStorage。
 *
 * 状态机（服务端强制）：
 *   open → acked → submitted → verified
 *                        ↘ rejected → open
 *
 * 权限（UI 与 store 共用）：
 *   dev / bb / wb  —— 只能 ack / submit
 *   qs / admin     —— ack / submit + verify / reject / reopen
 *   client         —— 只读
 *
 * 错误约定：所有失败都返回 {ok:false, error, kind, fixes}，不静默吞。
 */
import { computed, reactive } from 'vue'
import rawData from '@/data/work-orders.json'
import { get, post, probe, withCursor, setToken } from '@/api/client'
import { currentProjectId } from '@/stores/workspace'
import { session } from '@/auth/session'

/** 全部合法状态 */
export const STATUSES = ['open', 'acked', 'submitted', 'verified', 'rejected']

/** 状态中文名（UI 直接显示） */
export const STATUS_LABEL = {
  open: '待承接',
  acked: '已承接',
  submitted: '待复验',
  verified: '已闭环',
  rejected: '已退回',
}

/** 状态 → Element Plus tag 类型 */
export const STATUS_TAG = {
  open: 'info',
  acked: 'warning',
  submitted: 'primary',
  verified: 'success',
  rejected: 'danger',
}

/** 角色中文名（未知角色原样显示） */
export const ROLE_LABEL = {
  dev: '开发',
  wb: '白盒',
  bb: '黑盒',
  qs: '验收方',
  admin: '管理员',
  client: '甲方（只读）',
}

/** 能承接/提交的角色 */
const SUBMIT_ROLES = ['dev', 'bb', 'wb', 'qs', 'admin']
/** 能复验/退回/重新开放的角色 */
const VERIFY_ROLES = ['qs', 'admin']

/** 离线提示（页面顶部必须原样展示） */
export const OFFLINE_NOTICE = '后端不可用：当前为只读演示（数据来自内置示例）'

const PAGE_LIMIT = 50

// ---------- 工具 ----------

function str(v) {
  if (v === null || v === undefined) return ''
  return typeof v === 'string' ? v : String(v)
}

function arr(v) {
  return Array.isArray(v) ? v : []
}

function isStatus(s) {
  return STATUSES.includes(s)
}

function errOf(problem, kind = 'invalid', fixes = []) {
  return { ok: false, error: str(problem) || '操作失败', kind, fixes: arr(fixes).map(str).filter(Boolean) }
}

/** 后端/客户端统一错误体 → store 返回体（带上可执行 fixes，不吞错） */
function apiFail(r) {
  return {
    ok: false,
    error: str(r?.error) || '请求失败',
    kind: str(r?.kind) || 'unknown',
    fixes: arr(r?.fixes).map(str).filter(Boolean),
    code: str(r?.code),
    hint: str(r?.hint),
    status: r?.status,
  }
}

function offlineFail() {
  return {
    ok: false,
    error: '后端不可用：当前为只读演示，写操作已禁用',
    kind: 'offline',
    fixes: ['恢复后端服务后刷新页面，再执行写操作'],
  }
}

/**
 * 把 token 同步给统一客户端（client.js 只认 sessionStorage['ah.token']）。
 * session.js 登录/restore 后 token 在 session.token，这里做桥接；两处都没有时
 * 客户端请求会按未登录处理，由页面展示 401 文案，而不是伪装成离线。
 */
function syncToken() {
  if (session.token) setToken(session.token)
}

// ---------- 服务端工单 → 本地视图模型 ----------

function normalizeSubmit(s) {
  if (!s || typeof s !== 'object') return null
  return {
    at: str(s.at) || '—',
    by: str(s.by) || '未署名',
    before: str(s.before),
    after: str(s.after),
    command: str(s.command),
    evidenceSha: str(s.evidenceSha || s.evidence_sha),
    note: str(s.note),
  }
}

function normalizeVerify(v) {
  if (!v || typeof v !== 'object') return null
  const result = ['verified', 'rejected', 'reopened'].includes(str(v.result)) ? str(v.result) : 'verified'
  return { at: str(v.at) || '—', by: str(v.by) || '未署名', result, note: str(v.note) }
}

/** 统一成页面/表格需要的形状（服务端字段名保持原样，另补 events/submits/verifies） */
function normalizeOrder(o) {
  if (!o || typeof o !== 'object') return null
  const id = str(o.id).trim()
  if (!id) return null
  return {
    id,
    project: str(o.project || o.project_id),
    title: str(o.title) || '（无标题）',
    severity: str(o.severity) || 'P2',
    module: str(o.module) || '未分类',
    assignee_role: str(o.assignee_role) || 'dev',
    status: isStatus(o.status) ? o.status : 'open',
    blocking: !!o.blocking,
    reproduce: arr(o.reproduce).map(str).filter(Boolean),
    actual: str(o.actual),
    expected: str(o.expected),
    acceptance: arr(o.acceptance).map(str).filter(Boolean),
    evidence_required: arr(o.evidence_required).map(str).filter(Boolean),
    note: str(o.note),
    ack_by: str(o.ack_by || o.ackBy),
    ack_at: str(o.ack_at || o.ackAt),
    created_at: str(o.created_at),
    events: arr(o.events),
    submits: arr(o.submits).map(normalizeSubmit).filter(Boolean),
    verifies: arr(o.verifies).map(normalizeVerify).filter(Boolean),
  }
}

// ---------- 状态 ----------

/** 页面唯一数据源：items 来自后端（或离线示例），next_cursor 用于游标分页 */
export const orderState = reactive({
  project: '',
  items: [],
  next_cursor: '',
  loading: false,
  offline: false,
  error: '',
})

/** 兼容旧导出：只读的当前工单列表 */
export const orders = computed(() => orderState.items)

// 内置示例（仅离线时展示；不在其中做任何状态变更）
const demoBase = (() => {
  try {
    const list = Array.isArray(rawData) ? rawData : arr(rawData?.orders)
    const project = (!Array.isArray(rawData) && str(rawData.project)) || 'EngRise'
    const meta = Array.isArray(rawData)
      ? {}
      : {
          base: str(rawData.base),
          generated_at: str(rawData.generated_at),
          generated_by: str(rawData.generated_by),
        }
    return { list, project, meta }
  } catch {
    return { list: [], project: 'EngRise', meta: {} }
  }
})()

/** 兼容旧导出：示例数据所属项目 / 元信息 / 是否有数据 */
export const orderProject = demoBase.project
export const orderMeta = demoBase.meta
export const dataOk = computed(() => orderState.items.length > 0)

function demoItems() {
  return demoBase.list
    .map((o) => normalizeOrder({ ...o, project: o.project || demoBase.project }))
    .filter(Boolean)
}

function enterOffline() {
  orderState.offline = true
  orderState.error = ''
  orderState.items = demoItems()
  orderState.next_cursor = ''
}

function itemById(id) {
  const key = str(id)
  return orderState.items.find((o) => o.id === key) || null
}

/** 用服务端返回的完整工单（含 events/submits/verifies）更新本地 items */
function mergeOrder(data) {
  const fresh = normalizeOrder(data)
  if (!fresh) return null
  const idx = orderState.items.findIndex((o) => o.id === fresh.id)
  if (idx >= 0) orderState.items.splice(idx, 1, fresh)
  else orderState.items.push(fresh)
  return fresh
}

// ---------- 读取 ----------

/**
 * 拉工单列表。
 * @param {{project?:string,status?:string,severity?:string,assignee?:string,cursor?:string}} q
 *   - cursor 为空 → 重置为第一页；非空 → 追加（游标分页，禁止 offset）
 *   - severity 服务端契约未提供，按返回结果在客户端过滤（如需全局按严重度筛选请分页拉全后再统计）
 * @returns {Promise<{ok:boolean, items?:any[], next_cursor?:string, offline?:boolean, error?:string, kind?:string, fixes?:string[]}>}
 */
export async function loadOrders({ project = '', status = '', severity = '', assignee = '', cursor = '' } = {}) {
  // 项目来自服务端列表（workspace），不再写死演示项目 ENG（黑盒 BB2-01/02）
  const wanted = String(project || '').trim()
  const resolved = currentProjectId(wanted)
  if (!resolved) {
    orderState.items = []
    orderState.next_cursor = ''
    orderState.error = '当前没有任何可访问的项目：请先在「项目与候选」里创建或加入项目'
    orderState.offline = false
    return { ok: false, error: orderState.error, fixes: ['到 /projects 创建项目', '或让管理员把你加入项目'] }
  }
  orderState.project = resolved
  project = resolved
  orderState.loading = true
  orderState.error = ''
  try {
    syncToken()

    // 每次进入页面/刷新都探测；后端恢复后无需改代码即可回到在线模式
    const up = await probe()
    if (!up) {
      enterOffline()
      return { ok: true, offline: true, items: orderState.items, next_cursor: '' }
    }
    if (orderState.offline) {
      orderState.offline = false
      orderState.items = []
      orderState.next_cursor = ''
    }

    const query = withCursor({
      project,
      status,
      assignee,
      cursor: str(cursor),
      limit: PAGE_LIMIT,
    })
    const r = await get('/orders' + query)
    if (!r.ok) {
      // 探测成功后请求仍失败：能判定为网络/超时则按离线处理，其余错误原样上报
      if (r.kind === 'network' || r.kind === 'timeout') {
        enterOffline()
        return { ok: true, offline: true, items: orderState.items, next_cursor: '' }
      }
      orderState.error = str(r.error) || '加载工单失败'
      return apiFail(r)
    }

    const data = r.data && typeof r.data === 'object' ? r.data : {}
    let list = arr(data.items).map(normalizeOrder).filter(Boolean)
    if (severity) list = list.filter((o) => o.severity === severity)

    if (cursor) {
      const seen = new Set(orderState.items.map((o) => o.id))
      orderState.items.push(...list.filter((o) => !seen.has(o.id)))
    } else {
      orderState.items = list
    }
    orderState.next_cursor = str(data.next_cursor)
    return { ok: true, items: list, next_cursor: orderState.next_cursor, offline: false }
  } finally {
    orderState.loading = false
  }
}

/** 拉单条详情（drawer 打开时补 events 时间线），返回更新后的工单 */
export async function loadOrder(id) {
  if (orderState.offline) return offlineFail()
  syncToken()
  const r = await get(`/orders/${encodeURIComponent(str(id))}`)
  if (!r.ok) return apiFail(r)
  return { ok: true, data: mergeOrder(r.data) }
}

// ---------- 状态查询 ----------

/** 工单当前状态；工单不存在返回 '' */
export function statusOf(id) {
  const item = itemById(id)
  return item ? item.status : ''
}

/** 记录（含 submits/verifies），无记录返回 null */
export function recordOf(id) {
  const item = itemById(id)
  if (!item) return null
  const events = arr(item.events)

  let submits = item.submits
  let verifies = item.verifies
  let ackBy = item.ack_by
  let ackAt = item.ack_at

  if (events.length) {
    submits = events
      .filter((e) => e.action === 'submit')
      .map((e) => normalizeSubmit({ ...(e.payload || {}), at: e.at, by: e.by || e.by_user }))
      .filter(Boolean)
    verifies = events
      .filter((e) => e.action === 'verify' || e.action === 'reopen')
      .map((e) => {
        if (e.action === 'reopen') return { at: str(e.at), by: str(e.by || e.by_user) || '未署名', result: 'reopened', note: str(e.payload?.note) }
        return normalizeVerify({ ...(e.payload || {}), at: e.at, by: e.by || e.by_user })
      })
      .filter(Boolean)
    const ackEvent = events.find((e) => e.action === 'ack')
    if (ackEvent) {
      ackBy = ackBy || str(ackEvent.by || ackEvent.by_user)
      ackAt = ackAt || str(ackEvent.at)
    }
  }

  return {
    status: item.status,
    ackBy,
    ackAt,
    submits,
    verifies,
  }
}

/** 最近一次动作（认领/提交/复验/退回/重开），没有则空 */
export function lastActionOf(id) {
  const item = itemById(id)
  if (!item) return { at: '', label: '' }
  const events = arr(item.events)
  if (events.length) {
    const labeled = events
      .map((e) => {
        let label = ''
        if (e.action === 'ack') label = '认领'
        else if (e.action === 'submit') label = '提交'
        else if (e.action === 'verify') label = str(e.payload?.result) === 'rejected' ? '退回' : '复验'
        else if (e.action === 'reopen') label = '重开'
        return { at: str(e.at), label }
      })
      .filter((e) => e.at && e.label)
    if (labeled.length) {
      labeled.sort((a, b) => a.at.localeCompare(b.at))
      return labeled[labeled.length - 1]
    }
  }
  // 列表接口不带 events：至少有 ack 时间就展示认领，避免整列空白
  if (item.ack_at) return { at: item.ack_at, label: '认领' }
  return { at: '', label: '' }
}

// ---------- 权限矩阵 ----------

export function canAck(role) {
  return SUBMIT_ROLES.includes(str(role))
}

export function canSubmit(role) {
  return SUBMIT_ROLES.includes(str(role))
}

export function canVerify(role) {
  return VERIFY_ROLES.includes(str(role))
}

export function canReject(role) {
  return VERIFY_ROLES.includes(str(role))
}

export function isReadOnly(role) {
  return !canAck(role)
}

// ---------- 状态机动作（全部走 API） ----------

/**
 * 认领：open → acked。
 * @param {string} id
 */
export async function ack(id) {
  if (orderState.offline) return offlineFail()
  const item = itemById(id)
  if (!item) return errOf('工单不存在或不在当前列表', 'notfound', ['刷新列表后重试'])
  if (item.status !== 'open') {
    return errOf(
      item.status === 'rejected'
        ? '工单已被退回：需先「重新开放」再认领'
        : `当前状态为「${STATUS_LABEL[item.status] || item.status}」，只有「待承接」可以认领`,
      'conflict',
      ['刷新列表确认最新状态'],
    )
  }
  syncToken()
  const r = await post(`/orders/${encodeURIComponent(item.id)}/ack`, { by: session.user?.name || '' })
  if (!r.ok) return apiFail(r)
  const fresh = mergeOrder(r.data)
  return { ok: true, status: fresh?.status || 'acked', data: r.data }
}

/**
 * 提交修复：acked → submitted。
 * payload 必须含 before / after / command / evidence_sha（缺一拒绝，64 hex 前端先校验）。
 */
export async function submit(id, payload) {
  if (orderState.offline) return offlineFail()
  const item = itemById(id)
  if (!item) return errOf('工单不存在或不在当前列表', 'notfound', ['刷新列表后重试'])
  if (item.status !== 'acked') {
    return errOf(
      item.status === 'open'
        ? '工单尚未承接：请先「认领工单」'
        : item.status === 'submitted'
          ? '已提交，等待复验：重复提交无效'
          : item.status === 'verified'
            ? '已闭环：不可再提交'
            : '工单已退回：需先「重新开放」并重新认领',
      'conflict',
      ['刷新列表确认最新状态'],
    )
  }

  const p = payload && typeof payload === 'object' ? payload : {}
  const before = str(p.before).trim()
  const after = str(p.after).trim()
  const command = str(p.command).trim()
  const evidence_sha = str(p.evidence_sha ?? p.evidenceSha).trim()
  const note = str(p.note).trim()

  const fixes = []
  if (!before) fixes.push('补充 before（修复前输出/响应）')
  if (!after) fixes.push('补充 after（修复后输出/响应）')
  if (!command) fixes.push('补充 command（可复跑的执行命令）')
  if (!evidence_sha) fixes.push('补充 evidence_sha（64 位 hex 证据哈希）')
  else if (!/^[0-9a-fA-F]{64}$/.test(evidence_sha)) {
    fixes.push('evidence_sha 必须是 64 位十六进制（0-9 / a-f）')
  }
  if (fixes.length) return errOf('提交缺少必填字段或格式不正确', 'invalid', fixes)

  syncToken()
  const r = await post(`/orders/${encodeURIComponent(item.id)}/submit`, {
    before,
    after,
    command,
    evidence_sha,
    note,
  })
  if (!r.ok) return apiFail(r)
  const fresh = mergeOrder(r.data)
  return { ok: true, status: fresh?.status || 'submitted', data: r.data }
}

/**
 * 复验：submitted → verified / rejected（服务端仅 qs/admin）。
 * @param {string} id
 * @param {'verified'|'rejected'} result
 * @param {string} [note]
 */
export async function verify(id, result, note = '') {
  if (orderState.offline) return offlineFail()
  const item = itemById(id)
  if (!item) return errOf('工单不存在或不在当前列表', 'notfound', ['刷新列表后重试'])
  const res = str(result).trim()
  if (res !== 'verified' && res !== 'rejected') {
    return errOf('复验结论必须是 verified 或 rejected', 'invalid', ['确认调用参数 result'])
  }

  const text = str(note).trim()
  if (res === 'rejected' && !text) {
    return errOf('退回必须填写原因（否则开发不知道改什么）', 'invalid', ['补充退回原因'])
  }

  if (item.status !== 'submitted') {
    return errOf(
      item.status === 'verified'
        ? '已复验通过，无需重复复验'
        : '只有「待复验」的工单可以复验/退回',
      'conflict',
      ['刷新列表确认最新状态'],
    )
  }

  syncToken()
  const r = await post(`/orders/${encodeURIComponent(item.id)}/verify`, { result: res, note: text })
  if (!r.ok) return apiFail(r)
  const fresh = mergeOrder(r.data)
  return { ok: true, status: fresh?.status || res, data: r.data }
}

/**
 * 退回：submitted → rejected（原因必填）。
 * @param {string} id
 * @param {string|{reason?:string,note?:string}} reason
 */
export async function reject(id, reason) {
  const payload = typeof reason === 'string' ? { reason } : reason || {}
  const text = str(payload.reason ?? payload.note).trim()
  if (!text) return errOf('退回必须填写原因（否则开发不知道改什么）', 'invalid', ['补充退回原因'])
  return verify(id, 'rejected', text)
}

/** 重新开放：rejected → open（服务端仅 qs/admin） */
export async function reopen(id, note = '') {
  if (orderState.offline) return offlineFail()
  const item = itemById(id)
  if (!item) return errOf('工单不存在或不在当前列表', 'notfound', ['刷新列表后重试'])
  if (item.status !== 'rejected') {
    return errOf('只有「已退回」的工单可以重新开放', 'conflict', ['刷新列表确认最新状态'])
  }
  syncToken()
  const r = await post(`/orders/${encodeURIComponent(item.id)}/reopen`, { note: str(note).trim() })
  if (!r.ok) return apiFail(r)
  const fresh = mergeOrder(r.data)
  return { ok: true, status: fresh?.status || 'open', data: r.data }
}

/** 清空内存状态（回到未加载；不写任何本地存储） */
export function resetOrderState() {
  orderState.items = []
  orderState.next_cursor = ''
  orderState.loading = false
  orderState.offline = false
  orderState.error = ''
  return true
}

// ---------- 统计 ----------

/** 顶部统计：总数 / P0 / 待承接 / 待复验 / 已闭环（基于已加载数据） */
export const orderStats = computed(() => {
  const list = orderState.items
  const st = (o) => o.status
  return {
    total: list.length,
    p0: list.filter((o) => o.severity === 'P0').length,
    p0Open: list.filter((o) => o.severity === 'P0' && st(o) !== 'verified').length,
    open: list.filter((o) => st(o) === 'open').length,
    submitted: list.filter((o) => st(o) === 'submitted').length,
    verified: list.filter((o) => st(o) === 'verified').length,
    rejected: list.filter((o) => st(o) === 'rejected').length,
    acked: list.filter((o) => st(o) === 'acked').length,
  }
})
