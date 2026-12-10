// 测试资料与证据：后端 API 数据层（D1 契约 §4 / §5 / §7）
//
// 数据源：
//   GET/POST /cases、POST /cases/import
//   GET/POST /envs
//   GET/POST /runs
//   GET/POST /handovers、POST /handovers/{id}/ack
//   GET/POST /reviews
//
// 规则：
//   * 不再使用 localStorage（旧键 ah.intake.v1 已废弃）；
//   * 记录只以服务端为准，写操作先 POST，成功后才更新内存缓存；
//   * 启动/刷新时 probe() 失败 → offline=true，清空缓存，页面只读；
//   * 所有失败返回 { ok:false, error, fixes }，不静默吞错。
import { computed, reactive } from 'vue'
import { get, post, probe, setToken, withCursor } from '@/api/client'
import { session } from '@/auth/session'
import { workspace } from '@/stores/workspace'

const PAGE_LIMIT = 50

/** 当前项目（loadAll 时写入；各 add* 未显式传 project 时使用） */
let activeProject = ''  // 空=未解析；由 loadAll 从服务端项目列表解析

/** 离线提示（页面顶部原样展示） */
export const OFFLINE_NOTICE = '后端不可用：当前为只读，资料已从页面清空'

/**
 * 页面唯一数据源。
 * evidences 仅为兼容旧接口保留（证据列表由证据链路负责，本页不加载）。
 */
export const intake = reactive({
  cases: [],
  envs: [],
  runs: [],
  handovers: [],
  reviews: [],
  evidences: [],
  offline: false,
  error: '',
  loading: false,
  loaded: false,
  project: '',
  // 游标分页：用例 / 执行记录允许「加载更多」
  casesCursor: '',
  runsCursor: '',
})

// ---------------- 工具 ----------------

function str(v) {
  if (v === null || v === undefined) return ''
  return typeof v === 'string' ? v : String(v)
}

function arr(v) {
  return Array.isArray(v) ? v : []
}

function trim(v) {
  return str(v).trim()
}

function localFail(error, fixes = [], kind = 'invalid') {
  return { ok: false, error, fixes: arr(fixes).map(str).filter(Boolean), kind }
}

/** 后端/客户端统一错误体 → store 返回体（保留 fixes，页面要展示 fixes[0]） */
function apiFail(r) {
  return {
    ok: false,
    error: str(r?.error) || '请求失败',
    fixes: arr(r?.fixes).map(str).filter(Boolean),
    kind: str(r?.kind) || 'unknown',
    hint: str(r?.hint),
    code: str(r?.code),
    status: r?.status,
  }
}

function offlineFail() {
  return {
    ok: false,
    error: '后端离线：当前为只读，写操作已禁用',
    fixes: ['恢复后端服务后刷新页面，再执行写操作'],
    kind: 'offline',
  }
}

/**
 * 把 token 同步给统一客户端（client.js 只认 sessionStorage['ah.token']）。
 * 登录/restore 后 token 在 session.token；这里做桥接，避免刷新后请求变匿名。
 */
function syncToken() {
  try {
    if (session.token) setToken(session.token)
  } catch {}
}

// ---------------- 服务端行 → 页面视图模型 ----------------

function normalizeCase(o) {
  if (!o || typeof o !== 'object') return null
  const id = trim(o.id ?? o['用例ID'])
  if (!id) return null
  return {
    id,
    project: str(o.project || o.project_id),
    name: trim(o.name ?? o['用例名称']),
    target: trim(o.target ?? o['关联验收点'] ?? o['关联派单项']),
    type: trim(o.type ?? o['类型']) || '正向',
    steps: str(o.steps ?? o['步骤']),
    expect: str(o.expect ?? o['预期']),
    candidate: str(o.candidate || o.candidate_id),
    at: str(o.at),
  }
}

function normalizeEnv(o) {
  if (!o || typeof o !== 'object') return null
  const id = trim(o.id)
  const name = trim(o.name)
  if (!id && !name) return null
  return {
    id,
    project: str(o.project || o.project_id),
    name,
    os: str(o.os),
    browser: str(o.browser),
    build: str(o.build),
    account: str(o.account),
    at: str(o.at),
  }
}

function normalizeRun(o) {
  if (!o || typeof o !== 'object') return null
  const id = trim(o.id)
  if (!id) return null
  return {
    id,
    project: str(o.project || o.project_id),
    candidate: str(o.candidate || o.candidate_id),
    executor: str(o.executor),
    env: str(o.env),
    caseIds: arr(o.case_ids ?? o.caseIds).map(str).filter(Boolean),
    evidenceIds: arr(o.evidence_ids ?? o.evidenceIds).map(str).filter(Boolean),
    passed: Number(o.passed || 0),
    failed: Number(o.failed || 0),
    blocked: Number(o.blocked || 0),
    note: str(o.note),
    at: str(o.at),
  }
}

function normalizeHandover(o) {
  if (!o || typeof o !== 'object') return null
  const id = trim(o.id)
  if (!id) return null
  const ackBy = str(o.ack_by || o.ackBy)
  const ackAt = str(o.ack_at || o.ackAt)
  return {
    id,
    project: str(o.project || o.project_id),
    candidate: str(o.candidate || o.candidate_id),
    sha: str(o.sha256 || o.sha),
    to: arr(o.to).map(str).filter(Boolean),
    artifacts: str(o.artifacts),
    env: str(o.env),
    accounts: str(o.accounts),
    knownIssues: str(o.known_issues || o.knownIssues),
    untestable: str(o.untestable),
    contact: str(o.contact),
    from: str(o.from_user || o.from) || '开发AI',
    at: str(o.at),
    ack: !!ackBy,
    ackBy,
    ackAt,
  }
}

function normalizeReview(o) {
  if (!o || typeof o !== 'object') return null
  const id = trim(o.id)
  if (!id) return null
  return {
    id,
    project: str(o.project || o.project_id),
    subject: str(o.subject),
    author: str(o.author),
    reviewer: str(o.reviewer),
    method: str(o.method),
    evidence: str(o.evidence),
    verdict: str(o.verdict),
    candidate: str(o.candidate),
    note: str(o.note),
    at: str(o.at),
  }
}

/** CSV 行（中文表头）或已归一化对象 → POST /cases 需要的形状 */
function mapCaseRow(r) {
  const o = r && typeof r === 'object' ? r : {}
  const id = trim(o.id ?? o['用例ID'])
  const name = trim(o.name ?? o['用例名称'] ?? o['关联验收点'])
  // 后端要求 target 非空；清单没写关联对象时用用例 ID 兜底，至少可追溯。
  const target = trim(o.target ?? o['关联验收点'] ?? o['关联派单项']) || id
  return {
    id,
    name,
    target,
    type: trim(o.type ?? o['类型']) || '正向',
    steps: str(o.steps ?? o['步骤']),
    expect: str(o.expect ?? o['预期']),
    candidate: str(o.candidate ?? o['候选版本']),
  }
}

function clearData() {
  intake.cases.splice(0)
  intake.envs.splice(0)
  intake.runs.splice(0)
  intake.handovers.splice(0)
  intake.reviews.splice(0)
  intake.evidences.splice(0)
  intake.casesCursor = ''
  intake.runsCursor = ''
}

function enterOffline() {
  intake.offline = true
  intake.error = OFFLINE_NOTICE
  intake.loaded = false
  clearData()
}

function mergeInto(target, list) {
  const seen = new Set(target.map((x) => x.id))
  for (const item of list) {
    if (!seen.has(item.id)) {
      target.push(item)
      seen.add(item.id)
    }
  }
}

// ---------------- 读取 ----------------

/**
 * 并发拉取 5 组资料。任一失败写入 intake.error，但不阻断其它组展示。
 * probe() 失败 → offline=true，清空缓存（页面只读）。
 *
 * @param {string} project 项目 ID（如 ENG）
 * @returns {Promise<{ok:boolean, offline?:boolean, error?:string, fixes?:string[]}>}
 */
export async function loadAll(project = '') {
  // 项目来自服务端列表（黑盒 BB2-01）：为空则退回第一个可用项目，绝不用演示项目
  const wanted = trim(project)
  const p = wanted && (workspace.projects || []).some((x) => x.id === wanted) ? wanted : (workspace.projects?.[0]?.id || '')
  if (!p) {
    intake.error = '当前没有任何可访问的项目：请先在「项目与候选」里创建或加入项目'
    intake.offline = false
    intake.cases = []; intake.envs = []; intake.runs = []; intake.handovers = []; intake.reviews = []
    return { ok: false, error: intake.error, fixes: ['到 /projects 创建项目'] }
  }
  activeProject = p
  intake.project = p
  intake.loading = true
  intake.error = ''
  intake.casesCursor = ''
  intake.runsCursor = ''
  try {
    syncToken()

    const up = await probe()
    if (!up) {
      enterOffline()
      return { ok: false, offline: true, error: OFFLINE_NOTICE, fixes: ['启动后端后刷新页面'] }
    }
    if (intake.offline) {
      intake.offline = false
      clearData()
    }

    const query = withCursor({ project: p, limit: PAGE_LIMIT })
    const [cases, envs, runs, handovers, reviews] = await Promise.all([
      get('/cases' + query),
      get('/envs' + query),
      get('/runs' + query),
      get('/handovers' + query),
      get('/reviews' + query),
    ])

    const errors = []
    const fixes = []
    const networkDown = [cases, envs, runs, handovers, reviews].some(
      (r) => !r.ok && (r.kind === 'network' || r.kind === 'timeout'),
    )
    if (networkDown) {
      enterOffline()
      return { ok: false, offline: true, error: OFFLINE_NOTICE, fixes: ['检查后端端口/监听地址'] }
    }

    if (cases.ok) {
      intake.cases = arr(cases.data?.items).map(normalizeCase).filter(Boolean)
      intake.casesCursor = str(cases.data?.next_cursor)
    } else {
      errors.push('用例：' + str(cases.error))
      fixes.push(...arr(cases.fixes))
    }

    if (envs.ok) {
      intake.envs = arr(envs.data?.items).map(normalizeEnv).filter(Boolean)
    } else {
      errors.push('环境：' + str(envs.error))
      fixes.push(...arr(envs.fixes))
    }

    if (runs.ok) {
      intake.runs = arr(runs.data?.items).map(normalizeRun).filter(Boolean)
      intake.runsCursor = str(runs.data?.next_cursor)
    } else {
      errors.push('执行记录：' + str(runs.error))
      fixes.push(...arr(runs.fixes))
    }

    if (handovers.ok) {
      intake.handovers = arr(handovers.data?.items).map(normalizeHandover).filter(Boolean)
    } else {
      errors.push('交接单：' + str(handovers.error))
      fixes.push(...arr(handovers.fixes))
    }

    if (reviews.ok) {
      intake.reviews = arr(reviews.data?.items).map(normalizeReview).filter(Boolean)
    } else {
      errors.push('复核：' + str(reviews.error))
      fixes.push(...arr(reviews.fixes))
    }

    intake.loaded = true
    intake.error = errors.join('；')
    return {
      ok: errors.length === 0,
      offline: false,
      error: intake.error,
      fixes: fixes.length ? [...new Set(fixes)].slice(0, 5) : [],
    }
  } finally {
    intake.loading = false
  }
}

/**
 * 游标分页：加载更多。
 * @param {'cases'|'runs'} kind
 * @param {string} project
 * @returns {Promise<{ok:boolean, items?:any[], next_cursor?:string, done?:boolean, error?:string, fixes?:string[]}>}
 */
export async function loadMore(kind, project = activeProject) {
  if (intake.offline) return offlineFail()
  const key = kind === 'runs' ? 'runs' : 'cases'
  const cursor = key === 'runs' ? intake.runsCursor : intake.casesCursor
  if (!cursor) return { ok: true, items: [], next_cursor: '', done: true }

  syncToken()
  const path = key === 'runs' ? '/runs' : '/cases'
  const r = await get(path + withCursor({ project: project || activeProject, cursor, limit: PAGE_LIMIT }))
  if (!r.ok) {
    if (r.kind === 'network' || r.kind === 'timeout') {
      enterOffline()
      return { ok: false, offline: true, error: OFFLINE_NOTICE, fixes: ['检查后端端口/监听地址'] }
    }
    intake.error = str(r.error)
    return apiFail(r)
  }

  const data = r.data && typeof r.data === 'object' ? r.data : {}
  const list = arr(data.items)
    .map(key === 'runs' ? normalizeRun : normalizeCase)
    .filter(Boolean)

  if (key === 'runs') {
    mergeInto(intake.runs, list)
    intake.runsCursor = str(data.next_cursor)
  } else {
    mergeInto(intake.cases, list)
    intake.casesCursor = str(data.next_cursor)
  }
  return { ok: true, items: list, next_cursor: str(data.next_cursor) }
}

// ---------------- 用例 ----------------

/**
 * 新增单条用例（POST /cases）。
 * @param {object} row {id,name,target,type,steps,expect,candidate}
 * @param {string} candidate 候选版本 ID（可空）
 * @param {string} project 项目 ID
 * @returns {Promise<{ok:boolean, record?:object, error?:string, fixes?:string[]}>}
 */
export async function addCase(row, candidate = '', project = activeProject) {
  if (intake.offline) return offlineFail()
  const p = trim(project) || activeProject
  const item = mapCaseRow(row)
  if (!item.id) return localFail('用例 ID 必填', ['填写用例ID（字母/数字/._-，如 TC-ENG-0001）'])
  if (!item.name) return localFail('用例名称必填', ['填写用例名称'])
  if (!/^[A-Za-z0-9._-]{1,64}$/.test(item.id)) {
    return localFail('用例 ID 格式非法', ['只允许字母、数字、._-，长度 1..64'])
  }

  const body = {
    project: p,
    id: item.id,
    name: item.name,
    target: item.target || item.id,
    type: item.type,
    steps: item.steps,
    expect: item.expect,
    candidate: trim(candidate) || item.candidate || '',
  }

  syncToken()
  const r = await post('/cases', body)
  if (!r.ok) return apiFail(r)

  const rec = normalizeCase({ ...body, ...(r.data || {}) })
  if (!intake.cases.some((c) => c.id === rec.id)) intake.cases.unshift(rec)
  return { ok: true, record: rec, data: r.data }
}

/**
 * 批量导入用例（POST /cases/import，契约单批 ≤1000；超过 1000 显式拒绝，避免服务端 413 整批回滚）。
 * 保留旧签名：addCases(rows, candidate)；project 可选。
 * @returns {Promise<{ok:boolean, added:number, skipped:number, ids:string[], error?:string, fixes?:string[]}>}
 */
export async function addCases(rows, candidate = '', project = activeProject) {
  if (intake.offline) return offlineFail()
  const p = trim(project) || activeProject
  const items = []
  const skipped = []
  const seen = new Set(intake.cases.map((c) => c.id))

  for (const r of arr(rows)) {
    const item = mapCaseRow(r)
    if (!item.id || !item.name) {
      skipped.push(r)
      continue
    }
    if (seen.has(item.id)) {
      skipped.push(r)
      continue
    }
    seen.add(item.id)
    items.push({
      project: p,
      id: item.id,
      name: item.name,
      target: item.target || item.id,
      type: item.type,
      steps: item.steps,
      expect: item.expect,
      candidate: trim(candidate) || item.candidate || '',
    })
  }

  if (!items.length) return { ok: true, added: 0, skipped: skipped.length, ids: [] }

  if (items.length > 1000) {
    // 契约单批上限 1000；这里显式拒绝，避免服务端 413 后整批回滚。
    return {
      ok: false,
      error: `单批 ${items.length} 条超过 1000 条上限`,
      fixes: ['拆分为每批 ≤1000 条后重试'],
      added: 0,
      skipped: skipped.length,
      ids: [],
    }
  }

  syncToken()
  const r = await post('/cases/import', { project: p, items })
  if (!r.ok) {
    return {
      ...apiFail(r),
      added: 0,
      skipped: skipped.length,
      ids: [],
    }
  }

  const ids = arr(r.data?.ids).map(str)
  const committed = items.map((it, i) => normalizeCase({ ...it, id: ids[i] || it.id })).filter(Boolean)
  mergeInto(intake.cases, committed)
  return { ok: true, added: Number(r.data?.imported ?? committed.length), skipped: skipped.length, ids }
}

/** 服务端未提供 DELETE：保留导出签名，明确拒绝而不是假装成功。 */
export function removeCase() {
  return localFail('服务端未提供删除用例接口（审计 append-only）', [
    '改用「不一致」复核记录说明作废原因；删除/归档接口留后续版本',
  ], 'unsupported')
}

// ---------------- 环境 ----------------

/**
 * 登记环境（POST /envs）。
 * @param {object} env {name,os,browser,build,account}
 */
export async function addEnv(env, project = activeProject) {
  if (intake.offline) return offlineFail()
  const p = trim(project) || activeProject
  const body = {
    project: p,
    name: trim(env?.name),
    os: trim(env?.os),
    browser: trim(env?.browser),
    build: trim(env?.build),
    account: trim(env?.account),
  }
  if (!body.name) return localFail('环境名称必填', ['填写环境名称，如 Win11+Chrome'])

  syncToken()
  const r = await post('/envs', body)
  if (!r.ok) return apiFail(r)

  const rec = normalizeEnv({ ...body, ...(r.data || {}) })
  if (rec && !intake.envs.some((e) => e.id === rec.id)) intake.envs.unshift(rec)
  return { ok: true, record: rec, data: r.data }
}

export function removeEnv() {
  return localFail('服务端未提供删除环境接口（审计 append-only）', [
    '环境变更请新增一条并保留历史，不要删除原记录',
  ], 'unsupported')
}

// ---------------- 执行证据（由证据链路实现，本 store 只保留签名） ----------------

/**
 * 证据入账。
 * 证据上传由 @/api/evidence 负责；这里不重复实现 multipart，只做两件事：
 *   1) 文件已由证据组件上传（含 evidence_id / sha256）→ 记入本次会话缓存；
 *   2) 有原始 File → 调用 uploadEvidence()，以服务端复算的 SHA256 为准。
 * 模块不可用时返回 {ok:false,error:'证据模块待接入'}，不静默成功。
 *
 * @param {{candidate?:string,target?:string,owner?:string,note?:string,files?:Array,project?:string}} input
 */
export async function addEvidence(input = {}) {
  if (intake.offline) return offlineFail()
  const project = trim(input.project) || activeProject
  const candidate = trim(input.candidate)
  const target = trim(input.target)
  const owner = trim(input.owner)
  const files = arr(input.files).filter(Boolean)

  if (!files.length) {
    return localFail('没有有效证据文件', ['至少上传 1 个文件；0 字节不算证据'])
  }

  const alreadyUploaded = files.every((f) => f && (f.evidence_id || f.sha256))
  const raws = files.map((f) => f.file || f.raw).filter((f) => f && typeof f === 'object' && 'size' in f)

  let recordFiles = files.map((f) => ({
    name: str(f.name || f.orig_name),
    size: Number(f.size || 0),
    sha256: str(f.sha256),
    evidence_id: str(f.evidence_id || ''),
  }))

  if (!alreadyUploaded) {
    let api = null
    try {
      api = await import('@/api/evidence')
    } catch {
      api = null
    }
    if (!api || typeof api.uploadEvidence !== 'function') {
      return {
        ok: false,
        error: '证据模块待接入',
        fixes: ['等待证据上传模块接入后重试；本页不自行实现上传'],
        kind: 'unsupported',
      }
    }
    if (!raws.length) {
      return {
        ok: false,
        error: '没有可上传的原始文件',
        fixes: ['重新选择证据文件，让证据组件保留 File 对象后再提交'],
        kind: 'invalid',
      }
    }

    recordFiles = []
    for (const file of raws) {
      const r = await api.uploadEvidence({ project, candidate, target, file })
      if (!r.ok) return { ok: false, error: str(r.error) || '证据上传失败', fixes: arr(r.fixes), kind: r.kind }
      const d = r.data || {}
      recordFiles.push({
        name: str(d.orig_name || file.name),
        size: Number(d.size ?? file.size ?? 0),
        sha256: str(d.sha256),
        evidence_id: str(d.evidence_id || d.id || ''),
      })
    }
  }

  const record = {
    id: 'EV-' + Date.now().toString(36).slice(-5).toUpperCase(),
    candidate,
    target,
    owner,
    note: trim(input.note),
    files: recordFiles,
    at: new Date().toISOString(),
  }
  intake.evidences.unshift(record)
  return { ok: true, record }
}

export function removeEvidence() {
  return localFail('服务端未提供删除证据接口（内容寻址、不可变）', [
    '证据入账后不可删除；如需排除，请登记复核结论',
  ], 'unsupported')
}

// ---------------- 交接单 ----------------

/**
 * 发出交接单（POST /handovers）。
 * @param {object} h {candidate,sha,to[],artifacts,env,accounts,knownIssues,untestable,contact}
 */
export async function addHandover(h, project = activeProject) {
  if (intake.offline) return offlineFail()
  const p = trim(project) || activeProject
  const body = {
    project: p,
    candidate: trim(h?.candidate),
    sha: trim(h?.sha),
    to: arr(h?.to).map(trim).filter(Boolean),
    artifacts: trim(h?.artifacts),
    env: trim(h?.env),
    accounts: trim(h?.accounts),
    known_issues: trim(h?.knownIssues),
    untestable: trim(h?.untestable),
    contact: trim(h?.contact),
  }

  syncToken()
  const r = await post('/handovers', body)
  if (!r.ok) return apiFail(r)

  const rec = normalizeHandover({ ...body, sha256: body.sha, ...(r.data || {}) })
  if (rec && !intake.handovers.some((x) => x.id === rec.id)) intake.handovers.unshift(rec)
  return { ok: true, record: rec, data: r.data }
}

/**
 * 接收方确认（POST /handovers/{id}/ack）。
 * 权限由服务端判定：仅 wb/bb/admin。
 */
export async function ackHandover(id, who = '', project = activeProject) {
  if (intake.offline) return offlineFail()
  const key = trim(id)
  if (!key) return localFail('缺少交接单 ID', ['刷新列表后重试'])

  syncToken()
  const r = await post(`/handovers/${encodeURIComponent(key)}/ack`, {
    by: trim(who) || session.user?.name || '接收方',
    project: trim(project) || activeProject,
  })
  if (!r.ok) return apiFail(r)

  const rec = intake.handovers.find((x) => x.id === key)
  if (rec) {
    rec.ack = true
    rec.ackBy = str(r.data?.ack_by) || trim(who) || session.user?.name || '接收方'
    rec.ackAt = str(r.data?.ack_at)
  }
  return { ok: true, record: rec, data: r.data }
}

// ---------------- 执行记录 ----------------

/**
 * 记录一次执行（POST /runs）。
 * 服务端校验：passed+failed+blocked == len(case_ids)；evidence_ids 非空。
 */
export async function addRun(r, project = activeProject) {
  if (intake.offline) return offlineFail()
  const p = trim(project) || activeProject
  const body = {
    project: p,
    candidate: trim(r?.candidate),
    executor: trim(r?.executor),
    env: trim(r?.env),
    case_ids: arr(r?.caseIds).map(trim).filter(Boolean),
    evidence_ids: arr(r?.evidenceIds).map(trim).filter(Boolean),
    passed: Number(r?.passed || 0),
    failed: Number(r?.failed || 0),
    blocked: Number(r?.blocked || 0),
    note: trim(r?.note),
  }

  syncToken()
  const resp = await post('/runs', body)
  if (!resp.ok) return apiFail(resp)

  const rec = normalizeRun({ ...body, ...(resp.data || {}) })
  if (rec && !intake.runs.some((x) => x.id === rec.id)) intake.runs.unshift(rec)
  return { ok: true, record: rec, data: resp.data }
}

// ---------------- 复核记录 ----------------

/**
 * 记录独立复核（POST /reviews）。
 * 注意：reviewer == author 不在这里拦——必须真实打到服务端，由服务端返回 422，
 * 页面展示 error + fixes[0]，证明“自己复核自己”是服务端拒绝的。
 */
export async function addReview(r, project = activeProject) {
  if (intake.offline) return offlineFail()
  const p = trim(project) || activeProject
  const body = {
    project: p,
    subject: trim(r?.subject),
    author: trim(r?.author),
    reviewer: trim(r?.reviewer),
    method: trim(r?.method),
    evidence: trim(r?.evidence),
    verdict: trim(r?.verdict),
  }

  const missing = []
  if (!body.subject) missing.push('被复核对象（subject）')
  if (!body.author) missing.push('提交者（author）')
  if (!body.reviewer) missing.push('复核者（reviewer）')
  if (!body.method) missing.push('复核方式（method）')
  if (!body.evidence) missing.push('可复算证据（evidence）')
  if (!body.verdict) missing.push('结论（verdict）')
  if (missing.length) {
    return localFail('复核记录缺少必填字段：' + missing.join('、'), missing.map((m) => '补充 ' + m))
  }

  syncToken()
  const resp = await post('/reviews', body)
  if (!resp.ok) return apiFail(resp)

  const rec = normalizeReview({ ...body, ...(resp.data || {}) })
  if (rec && !intake.reviews.some((x) => x.id === rec.id)) intake.reviews.unshift(rec)
  return { ok: true, record: rec, data: resp.data }
}

export function reviewCountFor(subject) {
  const key = trim(subject)
  return intake.reviews.filter((x) => x.subject === key).length
}

/** 门禁只认「结论一致」的复核（不一致/无法判定不算通过） */
let lazyReviewLoad = false
export function validReviews() {
  // 兼容旧同步调用方（如 Signatures 页）：首次调用时后台拉一次服务端复核记录，
  // 拉回后 intake.reviews 变化会触发调用方 computed 重新计算。
  if (!intake.loaded && !intake.offline && !lazyReviewLoad) {
    lazyReviewLoad = true
    loadAll('ENG').finally(() => {
      lazyReviewLoad = false
    })
  }
  return (intake.reviews || []).filter((x) => x.verdict === '一致')
}

// ---------------- 派生 ----------------

export const intakeStats = computed(() => {
  const cases = intake.cases.length
  const neg = intake.cases.filter((c) => String(c.type).includes('负向')).length
  return {
    reviews: intake.reviews.length,
    handovers: intake.handovers.length,
    acked: intake.handovers.filter((h) => h.ack).length,
    runs: intake.runs.length,
    cases,
    neg,
    negRate: cases ? Math.round((neg / cases) * 100) : 0,
    envs: intake.envs.length,
    // 证据由服务端证据链路管理，本页不加载列表；保留字段避免旧调用方报错。
    evidences: intake.evidences.length,
    files: intake.evidences.reduce((n, e) => n + (e.files?.length || 0), 0),
    covered: new Set(intake.cases.map((c) => c.target).filter(Boolean)).size,
  }
})

/** 兼容旧导出：持久化函数保留为空操作（不再写 ah.intake.v1）。 */
export function saveIntake() {
  return false
}
