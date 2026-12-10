// 工作区：项目 / 候选版本的唯一真源是服务端（GET /projects、GET /candidates）。
// 本地 seed 只在后端不可用时作为「离线演示数据」，source='local' 时写操作在页面禁用。
// 项目/候选版本不再写 localStorage（旧 key 也不再读取，避免出现第二份真源）。
//
// 项目画像（扩展包 / 形态基线 / 能力选择 / 部署登记）同样以服务端为唯一真源：
//   GET /projects/{id}/profile → 合并进项目对象（服务端优先；无记录时服务端返回默认值）
//   PUT /projects/{id}/profile ← 保存（见 saveProjectProfile）
// 这样硬刷新后画像不再回默认值（原缺陷：四项只活在前端内存）。
import { computed, reactive } from 'vue'
import { projects as seedProjects, candidates as seedCandidates, findings } from '@/data/mock'
import { dispatches, tasks } from '@/data/tasks'
import { CORE_PACK, normalizePacks, recommendPacks } from '@/stores/rolepacks'
import * as projectsApi from '@/api/projects'
import * as profileApi from '@/api/profile'
import { getToken } from '@/api/client'

/** 项目 ID 契约：首字母大写，2–16 位，仅大写字母/数字/_/-（server/api_projects.cpp） */
export const PROJECT_ID_RE = /^[A-Z][A-Z0-9_-]{1,15}$/
/** SHA256：64 位十六进制 */
export const SHA256_RE = /^[a-f0-9]{64}$/i

function clone(v) {
  return JSON.parse(JSON.stringify(v))
}

export const workspace = reactive({
  projects: clone(seedProjects),
  candidates: clone(seedCandidates),
  // 'api' = 服务端真源；'local' = 后端不可用，展示离线演示数据
  source: 'local',
  loading: false,
  error: '',
  startedAt: '',
  updatedAt: '',
  // 兼容旧页面提示：true = 当前展示的是演示数据
  fromSeed: true,
})

// 旧项目没有 packs 字段：按已知事实补一次推荐值（核心恒开），不覆盖已有选择
backfillProjectPacks()

/**
 * 兼容导出：项目/候选版本落服务端，本函数只更新时间戳。
 * 这里绝不把 projects/candidates 写回 localStorage（否则会出现两份真源）。
 * localStorage 的其它键（prefs 等）由各自 store 维护，不受影响。
 */
export function persist() {
  workspace.updatedAt = new Date().toISOString()
}

// ---------------- 服务端数据归一化 ----------------
const CANDIDATE_STATUS_CN = {
  draft: '草稿',
  frozen: '冻结',
  superseded: '被取代',
  草稿: '草稿',
  冻结: '冻结',
  被取代: '被取代',
}

/** 服务端状态（draft/frozen/superseded）→ 页面中文状态；未知值原样保留 */
export function normalizeCandidateStatus(status) {
  const raw = String(status || '').trim()
  return CANDIDATE_STATUS_CN[raw] || CANDIDATE_STATUS_CN[raw.toLowerCase()] || raw || '草稿'
}

/** 环境字段兼容字符串 / {note:...} / 任意对象；只用于展示，不反推业务 */
function envText(env) {
  if (env === null || env === undefined) return ''
  if (typeof env === 'string') return env.trim()
  if (Array.isArray(env)) return env.map((x) => envText(x)).filter(Boolean).join(' / ')
  if (typeof env === 'object') {
    if (typeof env.note === 'string' && env.note.trim()) return env.note.trim()
    return Object.entries(env)
      .map(([k, v]) => `${k}=${typeof v === 'object' ? JSON.stringify(v) : v}`)
      .join(' / ')
  }
  return String(env)
}

/** ISO 时间 → 列表可读时间（保留非 ISO 原值，避免二次解析失败） */
function displayTime(v) {
  const s = String(v || '').trim()
  if (!s) return ''
  if (/^\d{4}-\d{2}-\d{2}T/.test(s)) return s.slice(0, 16).replace('T', ' ')
  return s
}

/**
 * 服务端项目行 → 页面项目对象。
 * 契约字段：id/name/kind/form/created_at/my_role。
 * 画像四项（扩展包/基线/能力/部署）不在项目行里，由 loadWorkspace 单独 GET
 * /projects/{id}/profile 后合并（见 applyServerProfile）；prev 只是「还没拿到画像时」的
 * 兜底显示，一旦服务端返回就以服务端为准。
 */
function normalizeProjectRow(raw, prev) {
  const src = raw && typeof raw === 'object' ? raw : {}
  const id = String(src.id || prev?.id || '').trim()
  const name = String(src.name || prev?.name || id || '未命名项目')
  const kind = String(src.kind || prev?.kind || '')
  const form = String(src.form || prev?.form || '')
  const p = {
    id,
    name,
    kind,
    form,
    industry: String(src.industry || prev?.industry || ''),
    owner: String(src.owner || src.my_role || prev?.owner || ''),
    stage: String(src.stage || prev?.stage || '规划中'),
    candidate: String(src.candidate || prev?.candidate || '—'),
    score: Number(src.score ?? prev?.score ?? 0) || 0,
    coverage: Number(src.coverage ?? prev?.coverage ?? 0) || 0,
    p0: Number(src.p0 ?? prev?.p0 ?? 0) || 0,
    blocking: !!(src.blocking ?? prev?.blocking),
    note: String(src.note || prev?.note || '已从服务端加载'),
    accessModes: Array.isArray(src.accessModes)
      ? src.accessModes.slice()
      : Array.isArray(prev?.accessModes)
        ? prev.accessModes.slice()
        : [],
    unverifiable: String(src.unverifiable || prev?.unverifiable || ''),
    capabilities: normalizeCapabilities(src.capabilities || prev?.capabilities || []),
    packs: normalizePacks(
      (Array.isArray(src.packs) && src.packs.length ? src.packs : prev?.packs) ||
        recommendPacks(projectFacts({ name, kind, form })).enabled,
    ),
    baseline: normalizeBaselineIds(src.baseline || prev?.baseline || []),
    deploy: normalizeDeploy(src.deploy || prev?.deploy),
    myRole: String(src.my_role || prev?.myRole || ''),
    createdAt: String(src.created_at || prev?.createdAt || ''),
  }
  return p
}

/**
 * 把服务端画像（GET /projects/{id}/profile 的 data）合并进项目对象。
 * 服务端优先：无记录时服务端自己返回默认值（packs=["核心"]），所以这里不做「前端猜一份」，
 * 避免出现两份互相矛盾的默认值。脏类型一律降级，绝不抛错/白屏。
 */
function applyServerProfile(project, data) {
  const src = data && typeof data === 'object' ? data : {}
  project.packs = normalizePacks(
    Array.isArray(src.packs) && src.packs.length ? src.packs : [CORE_PACK],
  )
  project.baseline = normalizeBaselineIds(src.baseline)
  project.capabilities = normalizeCapabilities(src.capabilities)
  project.deploy = normalizeDeploy(src.deploy)
  // 'server' = 服务端有记录；'default' = 服务端无记录，当前展示的是默认值
  project.profileSource = src.exists === false ? 'default' : 'server'
  project.profileUpdatedAt = String(src.updated_at || '')
  project.profileUpdatedBy = String(src.updated_by || '')
  return project
}

/** 服务端候选行 → 页面候选对象（sha256/built_at/project_id → sha/builtAt/project） */
function normalizeCandidateRow(raw, prev) {
  const src = raw && typeof raw === 'object' ? raw : {}
  const c = {
    id: String(src.id || prev?.id || ''),
    project: String(src.project || src.project_id || prev?.project || ''),
    version: String(src.version || prev?.version || ''),
    status: src.status ? normalizeCandidateStatus(src.status) : (prev?.status || '草稿'),
    sha: String(src.sha256 || src.sha || prev?.sha || ''),
    builtAt: displayTime(src.built_at || src.builtAt || prev?.builtAt || ''),
    env: envText(src.env) || prev?.env || '—',
    note: String(src.note || prev?.note || ''),
    frozenAt: String(src.frozen_at || prev?.frozenAt || ''),
  }
  return c
}

/** 离线演示：所有写操作统一返回同一形状，页面据此显示 disabled 的原因 */
function offlineWrite(action) {
  return {
    ok: false,
    data: null,
    error: `后端不可用：本地演示数据，已禁用${action}`,
    code: 'OFFLINE',
    fixes: ['启动后端（GET /api/v1/health 返回 ok）后点顶部「刷新」切回服务端数据'],
    kind: 'network',
  }
}

/** 后端不可用：整块回落到 seed 演示数据，并记录原因给页面顶部黄条 */
function applyLocalFallback(message) {
  const projects = clone(seedProjects)
  const candidates = clone(seedCandidates)
  workspace.projects.splice(0, workspace.projects.length, ...projects)
  workspace.candidates.splice(0, workspace.candidates.length, ...candidates)
  workspace.source = 'local'
  workspace.fromSeed = true
  workspace.startedAt = ''
  workspace.error = message || '后端不可用，已切换到本地演示数据'
  backfillProjectPacks()
  backfillProjectDeploy()
  workspace.updatedAt = ''
}

/**
 * 加载工作区：GET /projects + 每个项目的 GET /candidates 与 GET /profile（并发）。
 * 项目/候选任一失败 → source='local' 并填充离线演示数据；成功 → source='api'。
 * 单个项目的画像读取失败不整块降级（画像只影响该项目的四项配置），
 * 但会把原因写进 workspace.error，页面顶部可见（保存时后端仍会给出 422/403 明细）。
 * 无返回值（页面读 workspace.loading / source / error）。
 */
let loadToken = 0
export async function loadWorkspace() {
  if (workspace.loading) return
  const myToken = ++loadToken
  workspace.loading = true
  workspace.error = ''
  try {
    const projectsRes = await projectsApi.listProjects()
    if (myToken !== loadToken) return
    if (!projectsRes.ok) {
      applyLocalFallback(`无法读取服务端项目：${projectsRes.error}${projectsRes.code ? `（${projectsRes.code}）` : ''}`)
      return
    }

    const rows = projectsApi.listItems(projectsRes.data).items
    const prevProjects = new Map(workspace.projects.map((p) => [p.id, p]))
    const prevCandidates = new Map(workspace.candidates.map((c) => [c.id, c]))

    const responses = await Promise.all(
      rows.map(async (raw) => {
        const id = String(raw?.id || '').trim()
        // 候选与画像按项目并发拉取：画像无记录时服务端返回默认值，不会 404 打断列表
        const [candidatesRes, profileRes] = await Promise.all([
          projectsApi.listCandidates(id),
          profileApi.getProfile(id),
        ])
        return { raw, candidatesRes, profileRes }
      }),
    )
    if (myToken !== loadToken) return

    const projects = []
    const candidates = []
    const failures = []
    const profileFailures = []
    for (const { raw, candidatesRes, profileRes } of responses) {
      const p = normalizeProjectRow(raw, prevProjects.get(String(raw?.id || '').trim()))
      // 服务端画像优先（服务端无记录时返回默认值 = 「无记录才用默认」）
      if (profileRes.ok) {
        applyServerProfile(p, profileRes.data)
      } else {
        p.profileSource = 'local'
        profileFailures.push(
          `${p.id || '?'}：${profileRes.error}${profileRes.fixes?.[0] ? `（${profileRes.fixes[0]}）` : ''}`,
        )
      }
      projects.push(p)
      if (!candidatesRes.ok) {
        failures.push(`${p.id || '?'}：${candidatesRes.error}`)
        continue
      }
      for (const row of projectsApi.listItems(candidatesRes.data).items) {
        const c = normalizeCandidateRow(row, prevCandidates.get(String(row?.id || '')))
        candidates.push(c)
      }
    }

    // 候选列表失败 = 工作区不完整，宁可整块降级，也不展示“只有项目没有候选”的假数据
    if (failures.length) {
      applyLocalFallback(`候选版本读取失败：${failures[0]}`)
      return
    }

    // 项目上的“当前候选”：取该项目的第一个候选（服务端按 built_at 倒序）
    for (const p of projects) {
      const own = candidates.find((c) => c.project === p.id)
      if (own) p.candidate = own.version
    }

    workspace.projects.splice(0, workspace.projects.length, ...projects)
    workspace.candidates.splice(0, workspace.candidates.length, ...candidates)
    workspace.source = 'api'
    workspace.fromSeed = false
    // 画像读取失败属于「局部降级」：继续用默认值展示，但必须让用户看见原因
    workspace.error = profileFailures.length
      ? `项目画像读取失败（当前按默认值展示，保存会失败）：${profileFailures[0]}`
      : ''
    workspace.updatedAt = new Date().toISOString()
  } catch (e) {
    if (myToken === loadToken) {
      applyLocalFallback(`读取工作区失败：${e && e.message ? e.message : String(e)}`)
    }
  } finally {
    if (myToken === loadToken) workspace.loading = false
  }
}

/** 页面可读的“当前数据来源” */
export function workspaceSourceLabel() {
  return workspace.source === 'api' ? '服务端' : '本地演示'
}

// 首屏 API 优先：已有令牌时在模块加载后立刻拉一次，避免从 /start 进入时仍显示 seed。
// 失败会由 loadWorkspace 自动回落本地演示；页面（Projects）仍可手动刷新重试。
if (typeof window !== 'undefined' && getToken()) {
  Promise.resolve().then(loadWorkspace).catch(() => {})
}

// ---------------- 项目 ----------------
function normalizeCapabilities(ids) {
  if (!Array.isArray(ids)) return []
  return [...new Set(ids.filter((x) => typeof x === 'string' && x.trim()).map((x) => x.trim()))]
}

/**
 * 从项目已知信息推导「扩展包事实」。
 * 只做保守推导：确凿能推的才置 true，其余交给用户在新建对话框里勾选。
 * - 接入方式含 B（安装包）→ hasInstaller
 * - 接入方式含 A（源码）→ 代码级，不直接触发任何包
 * - 项目名 / 产品形态（含行业）出现 相册·照片·用户·客户·账号 → hasPersonalData
 */
export function projectFacts(project) {
  const p = project || {}
  const modes = Array.isArray(p.accessModes) ? p.accessModes : []
  const text = `${p.name || ''} ${p.kind || ''} ${p.form || ''} ${p.industry || ''}`
  return {
    hasPersonalData: ['相册', '照片', '用户', '客户', '账号'].some((w) => text.includes(w)),
    hasCapture: false,
    publicNet: false,
    sensitiveData: false,
    installsCert: false,
    needsA11y: false,
    hasInstaller: modes.includes('B'),
    multiOS: false,
    externalDelivery: false,
  }
}

/** 旧数据补 packs 字段（一次性迁移，只补不覆盖用户已选） */
function backfillProjectPacks() {
  let changed = false
  for (const p of workspace.projects) {
    if (Array.isArray(p.packs) && p.packs.length) continue
    p.packs = recommendPacks(projectFacts(p)).enabled
    changed = true
  }
  if (changed) persist()
}

/**
 * 新建项目：先落服务端（POST /projects），再 PUT 画像（扩展包/基线/能力/部署），
 * 最后补内存项目对象。失败返回 {ok:false,error,code,fixes,kind}，由页面显示 error + fixes[0]。
 * 画像 PUT 失败不回滚项目（项目已落库），但把原因放进 profileWarning 由页面提示。
 */
export async function addProject({
  id, name, kind, form, industry = '', owner, capabilities = [], accessModes = [], unverifiable = '',
  packs = [CORE_PACK], baseline = [], deploy,
} = {}) {
  const pid = String(id || '').trim()
  const pname = String(name || '').trim()
  const pkind = String(kind || '').trim()
  const pform = String(form || '').trim()

  const fixes = []
  if (!pid) fixes.push('项目 ID 不能为空（大写字母开头，2–16 位，如 ENG）')
  else if (!PROJECT_ID_RE.test(pid)) {
    fixes.push('项目 ID 必须匹配 ^[A-Z][A-Z0-9_-]{1,15}$（大写字母开头，2–16 位，仅大写字母/数字/_/-）')
    fixes.push('非法示例：eng（小写）、EN G（含空格）、E（太短）')
  }
  if (!pname) fixes.push('项目名称不能为空')
  if (pname.length > 128) fixes.push('项目名称最多 128 个字符')
  if (pkind.length > 64) fixes.push('产品形态最多 64 个字符')
  if (pform.length > 64) fixes.push('形态基线名最多 64 个字符')
  if (fixes.length) {
    return { ok: false, data: null, error: '项目参数不合法', code: 'CLIENT_VALIDATION', fixes, kind: 'invalid' }
  }

  if (workspace.source !== 'api') return offlineWrite('新建项目')

  const res = await projectsApi.createProject({ id: pid, name: pname, kind: pkind, form: pform })
  if (!res.ok) return res

  const p = normalizeProjectRow({ ...res.data, id: pid, name: pname, kind: pkind, form: pform }, null)
  p.owner = owner || p.owner || ''
  p.industry = industry || ''
  p.accessModes = Array.isArray(accessModes) ? accessModes.slice() : []
  p.unverifiable = unverifiable || ''
  p.capabilities = normalizeCapabilities(capabilities)
  p.packs = normalizePacks(packs && packs.length ? packs : recommendPacks(projectFacts(p)).enabled)
  p.baseline = normalizeBaselineIds(baseline)
  p.deploy = normalizeDeploy(deploy)
  p.note = '已在服务端创建'
  workspace.projects.unshift(p)
  workspace.fromSeed = false

  // 画像必须紧接着落库：否则新建时勾的扩展包/基线/能力/部署登记一刷新就回默认（本任务的核心缺陷）。
  const saved = await saveProjectProfile(p.id)
  let profileWarning = ''
  if (!saved.ok) {
    profileWarning = `项目已创建，但画像保存失败：${saved.error}${saved.fixes?.[0] ? `；${saved.fixes[0]}` : ''}`
    p.note = `已在服务端创建（画像未落库：${saved.error}）`
    workspace.error = profileWarning
  }
  persist()
  return {
    ok: true, data: p, project: p, error: '', code: '', fixes: [], kind: 'ok', profileWarning,
  }
}

/** 覆盖项目的扩展包开关，返回项目对象；项目不存在返回 false */
export function setProjectPacks(projectId, ids) {
  const p = workspace.projects.find((x) => x.id === projectId)
  if (!p) return false
  p.packs = normalizePacks(ids)
  workspace.fromSeed = false
  persist()
  return p
}


/** 覆盖项目的已选能力（能力 ID 数组），返回项目对象；项目不存在返回 false */
export function setProjectCapabilities(projectId, ids) {
  const p = workspace.projects.find((x) => x.id === projectId)
  if (!p) return false
  p.capabilities = normalizeCapabilities(ids)
  workspace.fromSeed = false
  persist()
  return p
}

/** 项目已选能力条数（兼容旧数据：没有 capabilities 字段按 0 条算） */
export function countCapabilities(project) {
  return Array.isArray(project?.capabilities) ? project.capabilities.length : 0
}

// ---------------- 部署信息（DEP-B01 单一入口 / DEP-B25 部署可见） ----------------
// 目的：把「部署形态、入口命令、镜像 tag/digest、NAS 路径、端口、访问地址」登记到项目上，
// 让验收页能看到现场到底怎么跑起来的；缺字段一律降级为 ''，不抛错、不白屏。
export const DEPLOY_MODES = [
  { value: 'docker-nas', label: 'NAS 单机 Docker', hint: '现场基线：一台 NAS 跑 docker compose' },
  { value: 'docker', label: 'Docker（通用）', hint: '任意 Linux 主机 docker run / compose' },
  { value: '裸机', label: '裸机（无容器）', hint: '直接装 systemd 服务或二进制' },
]

const DEPLOY_FIELDS = ['mode', 'entryCmd', 'imageTag', 'imageDigest', 'dataPath', 'port', 'url', 'notes']

function deployText(v) {
  if (typeof v === 'string') return v.trim()
  return v == null ? '' : String(v).trim()
}

/** 空登记：唯一默认值，避免各处散落字面量 */
export function emptyDeploy() {
  return {
    mode: 'docker-nas',
    entryCmd: '',
    imageTag: '',
    imageDigest: '',
    dataPath: '',
    port: '',
    url: '',
    notes: '',
  }
}

/** 归一化部署信息：缺字段 / 脏类型 / 未知形态全部降级，绝不抛错 */
export function normalizeDeploy(raw) {
  const src = raw && typeof raw === 'object' && !Array.isArray(raw) ? raw : {}
  const mode = DEPLOY_MODES.some((m) => m.value === src.mode) ? src.mode : 'docker-nas'
  const out = emptyDeploy()
  out.mode = mode
  for (const k of DEPLOY_FIELDS) {
    if (k === 'mode') continue
    out[k] = deployText(src[k])
  }
  return out
}

/** 项目上的部署信息（只读用途）；没有登记时返回全空对象 */
export function deployOf(project) {
  return normalizeDeploy(project?.deploy)
}

/** 部署形态中文名 */
export function deployModeLabel(mode) {
  return DEPLOY_MODES.find((m) => m.value === mode)?.label || '未登记形态'
}

/**
 * 部署登记缺口：按 DEP 条款给出「缺什么 / 对应哪条」。
 * 只在页面上做提示，不拦截保存（现场可能先登记一部分）。
 */
export function deployGaps(project) {
  const d = deployOf(project)
  const gaps = []
  if (!d.entryCmd) gaps.push({ key: 'entryCmd', label: '入口命令', dep: 'DEP-B01' })
  if (!d.imageTag) gaps.push({ key: 'imageTag', label: '镜像 tag', dep: 'DEP-B03' })
  if (!d.imageDigest) gaps.push({ key: 'imageDigest', label: '镜像 digest', dep: 'DEP-B03' })
  if (!d.dataPath) gaps.push({ key: 'dataPath', label: 'NAS 数据路径', dep: 'DEP-B04' })
  if (!d.port) gaps.push({ key: 'port', label: '端口', dep: 'DEP-B06' })
  if (!d.url) gaps.push({ key: 'url', label: '访问地址', dep: 'DEP-B26' })
  return gaps
}

/** 旧数据补 deploy 字段（只补缺失，不覆盖用户已登记内容） */
function backfillProjectDeploy() {
  let changed = false
  for (const p of workspace.projects) {
    if (p.deploy && typeof p.deploy === 'object' && !Array.isArray(p.deploy)) continue
    p.deploy = emptyDeploy()
    changed = true
  }
  if (changed) persist()
}

/** 覆盖项目的部署登记，返回项目对象；项目不存在返回 false */
export function setProjectDeploy(projectId, deploy) {
  const p = workspace.projects.find((x) => x.id === projectId)
  if (!p) return false
  p.deploy = normalizeDeploy(deploy)
  workspace.fromSeed = false
  persist()
  return p
}

// ---------------- 项目画像落库（扩展包 / 基线 / 能力 / 部署） ----------------
// 唯一写入口：先 PUT 服务端，成功后再更新内存；失败原样返回 {ok:false,error,code,fixes,kind}，
// 由页面显示 error + fixes[0]（同 API 契约 §0）。幂等由服务端保证：同一份内容重复保存
// 返回 changed:false，不新增审计事件。
/**
 * @param {string} projectId
 * @param {{packs?:string[],baseline?:string[],capabilities?:string[],deploy?:object}} [patch]
 *        省略的字段用项目对象上的当前值（即「整份画像」保存，不做局部覆盖歧义）。
 */
export async function saveProjectProfile(projectId, patch = {}) {
  const p = workspace.projects.find((x) => x.id === projectId)
  if (!p) {
    return {
      ok: false, data: null, error: '项目不存在或已被删除', code: 'ACC-404-001',
      fixes: ['刷新项目列表后重试'], kind: 'notfound',
    }
  }
  if (workspace.source !== 'api') return offlineWrite('保存项目画像')

  const payload = {
    packs: normalizePacks(patch.packs !== undefined ? patch.packs : p.packs),
    baseline: normalizeBaselineIds(patch.baseline !== undefined ? patch.baseline : p.baseline),
    capabilities: normalizeCapabilities(
      patch.capabilities !== undefined ? patch.capabilities : p.capabilities,
    ),
    deploy: normalizeDeploy(patch.deploy !== undefined ? patch.deploy : p.deploy),
  }

  const res = await profileApi.saveProfile(p.id, payload)
  if (!res.ok) {
    // 失败不动内存：页面上的画像保持用户看到的最后一份，避免「显示成功其实没落库」
    workspace.error = `项目画像保存失败：${res.error}`
    return res
  }

  applyServerProfile(p, res.data)
  p.note = res.data?.changed === false ? '画像已是最新（未重复写审计）' : '画像已保存到服务端'
  workspace.fromSeed = false
  workspace.error = ''
  persist()
  return {
    ok: true, data: p, project: p, error: '', code: '', fixes: [], kind: 'ok',
    changed: res.data?.changed !== false,
  }
}

// 旧项目没有 deploy 字段：补一份空登记（必须在 DEPLOY_MODES/normalizeDeploy 初始化之后执行）
backfillProjectDeploy()

/** 接入方式 → 能验到什么深度（与 docs/接入方式与证据可得性 一致） */
export const ACCESS_MODES = [
  { value: 'A', label: 'A 源码仓', maxLevel: 'L4', can: '静态扫描 / 单测 / 依赖 / 代码级越权', cannot: '现场部署差异' },
  { value: 'B', label: 'B 安装包', maxLevel: 'L3', can: '签名 / 安装卸载 / 升级回滚 / 离线', cannot: '单测覆盖率 / 代码级缺陷' },
  { value: 'C', label: 'C 运行实例', maxLevel: 'L3', can: '功能 / UI / 接口 / 权限 / 性能', cannot: '代码级证据' },
  { value: 'D', label: 'D 离线探测器', maxLevel: 'L3', can: '内网取证（等价运行态）', cannot: '需服务端配合的深层检查' },
]

/** 由接入方式推导"这个项目最高能到的证据等级"与"必然不可验证的项" */
export function capabilityBoundary(project) {
  const modes = project?.accessModes || []
  if (!modes.length) return { level: 'L1', levelName: '仅登记', cannot: ['未登记接入方式：无法判定任何深度'] }
  const hasSource = modes.includes('A')
  const hasPackage = modes.includes('B')
  const hasRuntime = modes.includes('C') || modes.includes('D')
  const cannot = []
  if (!hasSource) cannot.push('单测覆盖率、代码级越权、事务边界、并发实现')
  if (!hasPackage) cannot.push('数字签名、安装/卸载残留、升级与回滚、离线安装')
  if (!hasRuntime) cannot.push('功能行为、接口响应、权限拦截、性能实测')
  const level = hasSource && hasRuntime ? 'L4' : (hasPackage || hasRuntime) ? 'L3' : 'L1'
  return { level, levelName: level === 'L4' ? '可复现+可复算' : level === 'L3' ? '行为可复现' : '仅包体', cannot }
}

// ---------------- 形态基线（Form Baseline） ----------------
// 数据源：web/src/data/form-baseline.json（{ forms, stats, items[] }）。
// 该文件由另一个 agent 生成、可能暂缺：这里用 import.meta.glob 动态加载，
// 文件不存在时构建不会失败，运行时会降级到下面的内置示例，页面绝不白屏。
const baselineModules = import.meta.glob('../data/form-baseline.json', { eager: true, import: 'default' })
const rawBaselineFile = Object.values(baselineModules)[0] || null

/** 内置兜底示例：只在 form-baseline.json 缺失/为空时使用，页面会明确标注「兜底示例」，不冒充真实基线 */
const FALLBACK_FORM_NAMES = ['Windows桌面', 'Web后台', 'CLI工具', '服务端API', '移动App']

const FALLBACK_ITEMS = [
  { id: 'WIN-B01', form: 'Windows桌面', name: '安装、升级、卸载可回滚', level: '必备', default: true,
    why: '桌面端必须能被普通用户装上并卸干净；卸载残留会让下一版本升级失败。',
    judge: '安装 → 使用 → 卸载 → 再安装：检查安装目录、注册表、服务、开始菜单与快捷方式残留。',
    evidence: '安装/卸载前后目录与注册表快照、卸载日志、重装成功记录。' },
  { id: 'WIN-B02', form: 'Windows桌面', name: '异常退出后可恢复', level: '必备', default: true,
    why: '桌面程序崩溃或断电后若丢数据，用户会直接判定不可用。',
    judge: '任务执行中强杀进程/断电，重启后检查未完成数据与恢复提示。',
    evidence: '崩溃转储、重启恢复截图、数据一致性校验结果。' },
  { id: 'WIN-B03', form: 'Windows桌面', name: '核心路径离线可用', level: '推荐', default: false,
    why: '桌面端常见内网/弱网环境，核心功能不应依赖随时在线。',
    judge: '断网后启动并走完主流程，检查离线提示与本地缓存。',
    evidence: '断网操作录屏/截图、离线缓存文件清单。' },
  { id: 'WIN-B04', form: 'Windows桌面', name: '多显示器与高 DPI 适配', level: '可选', default: false,
    why: '办公机常见 125%/150% 缩放与双屏，错位会直接影响可用性。',
    judge: '在 100%/150% 缩放、单屏/双屏下检查窗口位置与文字裁切。',
    evidence: '各缩放比例截图、窗口坐标与尺寸记录。' },

  { id: 'WEB-B01', form: 'Web后台', name: '登录态与权限拦截', level: '必备', default: true,
    why: '后台页面天然按角色分工，越权可见/可操作是最常见的形态缺口。',
    judge: '用低权限账号直接访问高权限路由与接口，检查前端隐藏与服务端拦截。',
    evidence: '不同角色截图、越权请求响应（403/401）、路由守卫日志。' },
  { id: 'WEB-B02', form: 'Web后台', name: '列表分页、筛选与空态', level: '必备', default: true,
    why: '后台以列表为主界面，数据量一大就会出现翻页丢筛选、空态无引导。',
    judge: '造 0 条/1 条/多页数据，验证分页、筛选、排序、空态与错误态。',
    evidence: '各状态截图、分页参数与接口响应。' },
  { id: 'WEB-B03', form: 'Web后台', name: '关键操作可审计', level: '推荐', default: false,
    why: '后台的增删改必须能追溯到人，否则出问题无法定责。',
    judge: '执行新建/修改/删除，检查审计日志的记录人、时间、对象与结果。',
    evidence: '审计页截图、日志导出文件。' },
  { id: 'WEB-B04', form: 'Web后台', name: '深链刷新不丢状态', level: '可选', default: false,
    why: '后台常用链接直接分享，刷新后筛选/页签丢失会显著降低效率。',
    judge: '在筛选/详情页直接刷新与粘贴链接，检查查询参数与页签恢复。',
    evidence: '刷新前后 URL 与页面状态截图。' },

  { id: 'API-B01', form: '服务端API', name: '鉴权与越权拦截', level: '必备', default: true,
    why: 'API 没有界面兜底，鉴权一旦缺失就是直接的数据泄露。',
    judge: '无 token、过期 token、他人资源 ID 三类请求逐接口验证。',
    evidence: '请求/响应报文、状态码、越权用例清单。' },
  { id: 'API-B02', form: '服务端API', name: '错误码与幂等', level: '必备', default: true,
    why: '调用方靠错误码分支处理；重复提交没有幂等会造成脏数据。',
    judge: '构造参数缺失/类型错误/重复提交，检查错误码、提示与数据条数。',
    evidence: '接口响应样例、重复提交前后数据快照。' },
  { id: 'API-B03', form: '服务端API', name: '限流与超时', level: '推荐', default: false,
    why: '没有限流和超时的 API 在异常流量下会整体拖垮。',
    judge: '压测超过阈值，检查限流响应与慢依赖超时后的降级。',
    evidence: '压测报告、限流/超时响应样例、监控曲线。' },
  { id: 'API-B04', form: '服务端API', name: '版本兼容与弃用策略', level: '可选', default: false,
    why: '接口一改就断老客户端，是服务端形态最常见的交付事故。',
    judge: '用旧版本参数调用新接口，检查兼容层与弃用告警。',
    evidence: '兼容性测试用例、弃用公告与版本路由配置。' },

  { id: 'APP-B01', form: '移动App', name: '弱网与断网提示', level: '必备', default: true,
    why: '移动端网络随时变化，无提示的转圈会被用户当成死机。',
    judge: '模拟 2G/断网/超时，检查加载态、失败提示与重试入口。',
    evidence: '弱网工具配置、各状态截图/录屏。' },
  { id: 'APP-B02', form: '移动App', name: '权限申请与拒绝降级', level: '必备', default: true,
    why: '相机/存储/通知被拒绝后若直接崩溃，主流程就走不下去。',
    judge: '首次申请、拒绝、永久拒绝三种情况分别走主流程。',
    evidence: '系统权限弹窗截图、拒绝后的页面表现。' },
  { id: 'APP-B03', form: '移动App', name: '前后台切换状态保持', level: '推荐', default: false,
    why: '移动端随时被切走，回来丢表单会让用户重复劳动。',
    judge: '填写一半切后台/锁屏再回来，检查表单与登录态。',
    evidence: '切换前后截图、进程被回收后的恢复记录。' },
  { id: 'APP-B04', form: '移动App', name: '深色模式与字号适配', level: '可选', default: false,
    why: '系统级深色模式与大字体会暴露写死颜色和固定高度的问题。',
    judge: '切换深色模式、放大系统字号，检查对比度与文字截断。',
    evidence: '各模式截图、对比度检测结果。' },

  { id: 'CLI-B01', form: 'CLI工具', name: '无网络可完成核心任务', level: '必备', default: true,
    why: 'CLI 工具常在服务器/内网使用，联网依赖会把简单任务变复杂。',
    judge: '全程断网启动并完成一次完整任务，检查是否有隐藏联网请求。',
    evidence: '断网环境录屏、抓包记录。' },
  { id: 'CLI-B02', form: 'CLI工具', name: '退出码与错误输出可判定', level: '必备', default: true,
    why: 'CLI 要被脚本调用，退出码不稳就无法自动化。',
    judge: '成功/参数错误/权限不足/依赖缺失四类场景检查退出码与 stderr。',
    evidence: '命令与输出样例、退出码记录。' },
  { id: 'CLI-B03', form: 'CLI工具', name: '配置与输出格式稳定', level: '推荐', default: false,
    why: '配置文件与 stdout 是事实接口，随意改动会打断下游流水线。',
    judge: '用旧配置/旧参数运行新版本，检查兼容与弃用提示。',
    evidence: '样本配置、输出对比、兼容性说明。' },
  { id: 'CLI-B04', form: 'CLI工具', name: '帮助与补全可用', level: '可选', default: false,
    why: '帮助信息缺失会让用户只能翻文档，补全能显著降低误用。',
    judge: '执行 --help 与子命令帮助，检查示例、参数说明与补全脚本。',
    evidence: '帮助输出截图、补全脚本安装验证。' },
]

const BASELINE_LEVEL_ORDER = ['必备', '推荐', '可选']

function baselineText(v) {
  return typeof v === 'string' ? v.trim() : (v == null ? '' : String(v).trim())
}

function normalizeBaselineLevel(v) {
  const s = baselineText(v).toLowerCase()
  if (['必备', '必需', '必须', 'p0', 'required', 'must', 'mandatory'].includes(s)) return '必备'
  if (['推荐', '建议', 'p1', 'recommended', 'should'].includes(s)) return '推荐'
  return '可选'
}

function baselineDefaultFlag(v, level) {
  if (v === undefined || v === null || v === '') return level === '必备'
  if (typeof v === 'boolean') return v
  if (typeof v === 'number') return v !== 0
  return ['true', '1', 'yes', 'y', '是', '默认', '必备'].includes(String(v).trim().toLowerCase())
}

/** 把外部数据里的 items 归一化：字段缺失也保留条目，绝不因为脏字段整页报错 */
function normalizeBaselineItems(rawItems, fallbackForm = '') {
  if (!Array.isArray(rawItems)) return []
  const out = []
  const seen = new Set()
  for (const raw of rawItems) {
    if (!raw || typeof raw !== 'object') continue
    const id = baselineText(raw.id || raw.key || raw.code || raw.slug)
    const name = baselineText(raw.name || raw.title || raw.label || id)
    if (!id && !name) continue
    const level = normalizeBaselineLevel(raw.level ?? raw.priority ?? raw.grade)
    const item = {
      id: id || name,
      form: baselineText(raw.form || raw.formKey || raw.formName) || fallbackForm,
      name: name || id,
      why: baselineText(raw.why || raw.reason || raw.risk),
      judge: baselineText(raw.judge || raw.criteria || raw.check || raw.rule),
      evidence: baselineText(raw.evidence || raw.evidenceRequired || raw.proof),
      level,
      default: baselineDefaultFlag(raw.default ?? raw.isDefault, level),
    }
    const key = `${item.form}::${item.id}`
    if (seen.has(key)) continue
    seen.add(key)
    out.push(item)
  }
  return out
}

/** forms 兼容数组 / 对象两种写法，并保留 key→name 别名供 items[].form 引用 */
function readBaselineForms(raw) {
  const forms = []
  const alias = new Map()
  const push = (name, keys = []) => {
    const n = baselineText(name)
    if (!n) return
    if (!forms.includes(n)) forms.push(n)
    alias.set(n, n)
    for (const k of keys) {
      const kk = baselineText(k)
      if (kk) alias.set(kk, n)
    }
  }
  const src = raw?.forms
  if (Array.isArray(src)) {
    for (const f of src) {
      if (typeof f === 'string') push(f)
      else if (f && typeof f === 'object') {
        push(f.name || f.form || f.label || f.title || f.key || f.id, [f.key, f.id, f.formKey])
      }
    }
  } else if (src && typeof src === 'object') {
    for (const [k, v] of Object.entries(src)) {
      if (typeof v === 'string') push(k, [k])
      else push(v?.name || v?.form || v?.label || v?.title || k, [k, v?.key, v?.id])
    }
  }
  return { forms, alias }
}

function buildBaseline(raw) {
  const { forms, alias } = readBaselineForms(raw)
  const rawItems = Array.isArray(raw) ? raw : raw?.items
  let items = normalizeBaselineItems(rawItems)
  items = items.map((it) => ({ ...it, form: alias.get(it.form) || it.form }))
  for (const it of items) {
    if (!it.form) it.form = forms[0] || ''
    if (it.form && !forms.includes(it.form)) forms.push(it.form)
  }
  items = items.filter((it) => !!it.form)
  if (!items.length) return null
  return { forms, items, stats: raw?.stats || {} }
}

const builtBaseline = rawBaselineFile ? buildBaseline(rawBaselineFile) : null
const baselineData = builtBaseline || {
  forms: FALLBACK_FORM_NAMES.slice(),
  items: normalizeBaselineItems(FALLBACK_ITEMS),
  stats: {},
}

/** 数据来源状态：页面据此提示「真实文件 / 内置兜底」，不影响任何接口调用 */
export const baselineSource = {
  file: 'web/src/data/form-baseline.json',
  fileLoaded: !!rawBaselineFile,
  usingFallback: !builtBaseline,
  formsCount: baselineData.forms.length,
  itemsCount: baselineData.items.length,
}

/** 5 个形态名称（来自数据文件；缺失时用内置兜底） */
export function formBaselineForms() {
  return baselineData.forms.slice()
}

/** 把项目上的产品形态（kind）映射到基线形态名；匹配不到返回 '' */
export function matchBaselineForm(kind) {
  const forms = baselineData.forms
  const raw = baselineText(kind)
  if (!raw || !forms.length) return ''
  const norm = (s) => baselineText(s).replace(/[\s/+、,，]/g, '').toLowerCase()
  const nraw = norm(raw)
  const exact = forms.find((f) => norm(f) === nraw)
  if (exact) return exact
  const aliases = [
    { hit: /桌面|windows|win/i, pick: /windows|桌面/i },
    { hit: /web|后台|browser|浏览器/i, pick: /web|后台|浏览器/i },
    { hit: /服务端|server|api|接口/i, pick: /服务端|server|api|接口/i },
    { hit: /移动|手机|android|ios|app|小程序/i, pick: /移动|android|ios|app|小程序/i },
    { hit: /cli|命令行|终端|控制台/i, pick: /cli|命令行|终端/i },
    { hit: /离线|便携|portable|单机/i, pick: /离线|便携|portable|单机/i },
  ]
  // 按 token 顺序逐个匹配：先直接前缀，再按别名（"桌面端 + Web" 会先命中桌面）
  for (const token of raw.split(/[\s/+、,，]+/).filter(Boolean)) {
    const t = norm(token)
    const direct = forms.find((f) => {
      const nf = norm(f)
      return nf === t || nf.startsWith(t) || t.startsWith(nf) || nf.includes(t) || t.includes(nf)
    })
    if (direct) return direct
    for (const a of aliases) {
      if (!a.hit.test(token)) continue
      const hit = forms.find((f) => a.pick.test(f))
      if (hit) return hit
    }
  }
  // 整串前缀兜底
  return forms.find((f) => {
    const nf = norm(f)
    return nraw.startsWith(nf) || nf.startsWith(nraw)
  }) || ''
}

/** 某个形态下的全部基线项 */
export function baselineItemsForForm(form) {
  const name = baselineText(form)
  if (!name) return []
  return baselineData.items.filter((it) => it.form === name)
}

/** 项目对应哪个基线形态：优先 form（新数据=产品形态），次选 kind（旧数据里的产品形态） */
export function resolveProjectBaselineForm(project) {
  const rawForm = baselineText(project?.form)
  if (rawForm && baselineData.forms.includes(rawForm)) return rawForm
  return matchBaselineForm(project?.kind || rawForm)
}

/** 项目对应形态下的基线项（按级别排序，必备在前） */
export function baselineItemsForProject(project) {
  const items = baselineItemsForForm(resolveProjectBaselineForm(project))
  return items.slice().sort(
    (a, b) => BASELINE_LEVEL_ORDER.indexOf(a.level) - BASELINE_LEVEL_ORDER.indexOf(b.level),
  )
}

export function normalizeBaselineIds(ids) {
  if (!Array.isArray(ids)) return []
  return [...new Set(ids.filter((x) => typeof x === 'string' && x.trim()).map((x) => x.trim()))]
}

/**
 * 基线覆盖率：checked 已勾选、required 该形态总项数、missing 未勾选项（对象数组）。
 * 数据缺失 / 形态不匹配时返回 { checked:0, required:0, missing:[] }，不抛错。
 */
export function baselineCoverage(project) {
  try {
    const items = baselineItemsForProject(project)
    const ids = new Set(normalizeBaselineIds(project?.baseline))
    const missing = items.filter((it) => !ids.has(it.id))
    return {
      checked: items.length - missing.length,
      required: items.length,
      missing,
      total: items.length,
      must: items.filter((it) => it.level === '必备').length,
      form: resolveProjectBaselineForm(project),
    }
  } catch {
    return { checked: 0, required: 0, missing: [], total: 0, must: 0, form: '' }
  }
}

/** 覆盖项目的基线勾选（只保留该形态下真实存在的 item.id）；项目不存在返回 false */
export function setProjectBaseline(projectId, ids) {
  const p = workspace.projects.find((x) => x.id === projectId)
  if (!p) return false
  const items = baselineItemsForProject(p)
  const valid = new Set(items.map((it) => it.id))
  const next = normalizeBaselineIds(ids)
  p.baseline = items.length ? next.filter((id) => valid.has(id)) : []
  workspace.fromSeed = false
  persist()
  return p
}

/** 基线项按级别分组（必备/推荐/可选；未知级别归到可选，保证全量展示） */
export function groupBaselineByLevel(items) {
  const groups = BASELINE_LEVEL_ORDER.map((level) => ({ level, items: [] }))
  for (const it of Array.isArray(items) ? items : []) {
    const g = groups.find((x) => x.level === it.level) || groups[groups.length - 1]
    g.items.push(it)
  }
  return groups.filter((g) => g.items.length)
}

/**
 * 删除项目：服务端没有删除接口（项目/证据 append-only）。
 * 返回统一失败形状，页面据此把按钮置灰并说明原因；不静默假装删成功。
 */
export function removeProject() {
  return {
    ok: false,
    data: null,
    error: '服务端不支持删除（append-only）',
    code: 'ACC-405-001',
    fixes: [
      '服务端 append-only：项目不可删除，只能停止后续提交',
      '如需“下架”，需服务端实现软删除（deleted_at + 审计，见 D2-08）',
    ],
    kind: 'unsupported',
  }
}

// ---------------- 复制为模板 ----------------

/**
 * 以现有项目为模板复制：仍在前端组织字段，但必须调用 createProject 落库。
 * 候选版本不复制：服务端 candidate.sha256 是全局 UNIQUE，同一构建产物只能登记一次；
 * 复制出来的项目是空候选的新项目（需要新构建产物再登记）。
 */
function deriveCopyId(srcId) {
  const base = String(srcId || 'P').toUpperCase().replace(/[^A-Z0-9_-]/g, '') || 'P'
  for (let n = 2; n < 100; n++) {
    const suffix = `-${n}`
    const id = (base.slice(0, 16 - suffix.length) + suffix).replace(/[^A-Z0-9_-]/g, '')
    if (!PROJECT_ID_RE.test(id)) continue
    if (!workspace.projects.some((p) => p.id === id)) return id
  }
  return `P${Date.now().toString(36).toUpperCase()}`.slice(0, 16)
}

export async function cloneProject(id, { name } = {}) {
  const src = workspace.projects.find((p) => p.id === id)
  if (!src) {
    return {
      ok: false, data: null, error: '项目不存在或已被删除', code: 'ACC-404-001',
      fixes: ['刷新项目列表后重试'], kind: 'notfound',
    }
  }
  const title = (name && String(name).trim()) || `${src.name} - 副本`
  const res = await addProject({
    id: deriveCopyId(src.id),
    name: title,
    kind: src.kind,
    form: src.form,
    industry: src.industry || '',
    owner: src.owner,
    capabilities: src.capabilities,
    accessModes: src.accessModes,
    unverifiable: src.unverifiable,
    packs: src.packs,
    baseline: src.baseline,
    deploy: src.deploy,
  })
  if (!res.ok) return res
  return { ...res, copiedCandidates: 0 }
}

// ---------------- 候选版本 ----------------

/** 候选 ID：C-<项目>-<时间戳36进制><随机>，满足服务端 ^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$ */
function generateCandidateId(project) {
  const proj = String(project || 'P').toUpperCase().replace(/[^A-Z0-9_-]/g, '') || 'P'
  const tail = Date.now().toString(36).toUpperCase() + Math.random().toString(36).slice(2, 6).toUpperCase()
  return `C-${proj}-${tail}`.slice(0, 64)
}

/**
 * 登记候选版本：SHA256 必须是 64 位十六进制（前端先拦，服务端再校验）。
 * 成功返回 {ok:true,candidate}；失败返回 {ok:false,error,code,fixes,kind}。
 */
export async function addCandidate({ id, project, version, sha, sha256, env, note } = {}) {
  const pid = String(project || '').trim()
  const ver = String(version || '').trim()
  const hash = String(sha256 || sha || '').trim().toLowerCase()

  const fixes = []
  if (!pid) fixes.push('所属项目不能为空')
  if (!ver) fixes.push('版本号不能为空（同一项目下不能重名）')
  if (!hash) fixes.push('SHA256 不能为空（64 位十六进制）')
  else if (!SHA256_RE.test(hash)) fixes.push(`SHA256 必须是 64 位十六进制（当前长度 ${hash.length}）`)
  if (fixes.length) {
    return { ok: false, data: null, error: '候选参数不合法', code: 'CLIENT_VALIDATION', fixes, kind: 'invalid' }
  }
  if (workspace.candidates.some((c) => c.project === pid && c.version === ver)) {
    return {
      ok: false, data: null, error: '该项目下已存在同名版本号', code: 'ACC-409-001',
      fixes: ['换一个版本号', '同 project+version 只能有一个候选'], kind: 'conflict',
    }
  }
  if (workspace.source !== 'api') return offlineWrite('登记候选版本')

  const cid = String(id || '').trim() || generateCandidateId(pid)
  const builtAt = new Date().toISOString()
  const res = await projectsApi.createCandidate({
    id: cid, project: pid, version: ver, sha256: hash, built_at: builtAt, env: env || '',
  })
  if (!res.ok) return res

  const c = normalizeCandidateRow({ ...res.data, note: note || '' })
  c.sha = c.sha || hash
  c.note = note || ''
  workspace.candidates.unshift(c)
  // 同步项目上的“当前候选”
  const p = workspace.projects.find((x) => x.id === pid)
  if (p) p.candidate = c.version
  workspace.fromSeed = false
  persist()
  return { ok: true, data: c, candidate: c, error: '', code: '', fixes: [], kind: 'ok' }
}

/** 冻结候选版本：调用 POST /candidates/{id}/freeze，成功后本地状态改「冻结」 */
export async function freezeCandidate(id) {
  const c = workspace.candidates.find((x) => x.id === id)
  if (!c) {
    return {
      ok: false, data: null, error: '候选版本不存在或已被删除', code: 'ACC-404-001',
      fixes: ['刷新列表后重试'], kind: 'notfound',
    }
  }
  if (c.status !== '草稿') {
    return {
      ok: false, data: null, error: `候选当前状态为「${c.status}」，只有草稿可冻结`, code: 'ACC-409-001',
      fixes: ['已冻结：无需重复操作', '被取代版本不可再冻结'], kind: 'conflict',
    }
  }
  if (!SHA256_RE.test(String(c.sha || ''))) {
    return {
      ok: false, data: null, error: '没有登记合法的 SHA256，不能冻结候选版本', code: 'CLIENT_VALIDATION',
      fixes: ['先登记 64 位十六进制 SHA256 的候选版本'], kind: 'invalid',
    }
  }
  if (workspace.source !== 'api') return offlineWrite('冻结候选版本')

  const res = await projectsApi.freezeCandidate(id)
  if (!res.ok) return res

  c.status = normalizeCandidateStatus(res.data?.status || 'frozen')
  c.frozenAt = String(res.data?.frozen_at || new Date().toISOString())
  workspace.fromSeed = false
  persist()
  return { ok: true, data: c, candidate: c, error: '', code: '', fixes: [], kind: 'ok' }
}

/**
 * 作废/删除候选版本：服务端没有删除接口，append-only 是硬语义。
 * 页面把按钮置灰 + tooltip，这里也返回失败形状兜底（防止其他入口绕过）。
 */
export function removeCandidate() {
  return {
    ok: false,
    data: null,
    error: '服务端不支持删除（append-only）',
    code: 'ACC-405-001',
    fixes: [
      '服务端 append-only：候选版本不可删除，也不能作废',
      '需要新版本时重新登记候选并冻结（旧版本保留为审计锚点）',
      '软删除需服务端实现 deleted_at + 审计（D2-08）',
    ],
    kind: 'unsupported',
  }
}

// ---------------- 清空 / 重置 ----------------
// 服务端为真源时不允许用本地操作覆盖列表（否则页面与 SQLite 不一致）；
// 只有离线演示（source='local'）才允许恢复 seed。
export function resetToDemo() {
  if (workspace.source === 'api') {
    workspace.error = '服务端为数据真源：不支持恢复演示数据（会与 SQLite 不一致）'
    return { ok: false, error: workspace.error, kind: 'unsupported' }
  }
  workspace.projects.splice(0, workspace.projects.length, ...clone(seedProjects))
  workspace.candidates.splice(0, workspace.candidates.length, ...clone(seedCandidates))
  workspace.fromSeed = true
  workspace.startedAt = ''
  backfillProjectPacks()
  backfillProjectDeploy()
  persist()
  return { ok: true }
}

export function clearAll() {
  if (workspace.source === 'api') {
    workspace.error = '服务端为数据真源：不支持清空工作区（append-only）'
    return { ok: false, error: workspace.error, kind: 'unsupported' }
  }
  workspace.projects.splice(0, workspace.projects.length)
  workspace.candidates.splice(0, workspace.candidates.length)
  workspace.fromSeed = false
  workspace.startedAt = ''
  persist()
  return { ok: true }
}

export function markStarted() {
  if (!workspace.startedAt) {
    workspace.startedAt = new Date().toISOString()
    persist()
  }
}

export function exportJson() {
  return JSON.stringify(
    { projects: workspace.projects, candidates: workspace.candidates, updatedAt: workspace.updatedAt },
    null,
    2,
  )
}

// ---------------- 派生 ----------------
export const projectCount = computed(() => workspace.projects.length)
export const candidateCount = computed(() => workspace.candidates.length)
export const frozenCount = computed(
  () => workspace.candidates.filter((c) => c.status === '冻结').length,
)

/** 八步主线：每一步都从真实数据推导状态，不用手填 */
// 用真实数据推导"这一步做没做"，而不是写死 false
export const deriveDone = computed(() => ({
  bound: workspace.projects.some((p) => p.candidate && p.candidate !== '—'),
  dispatched: dispatches.some((d) => d.status !== '未派'),
  taskRun: tasks.some((t) => t.result === '通过' || t.result === '卡住'),
  finding: findings.length > 0,
  gatePassed: false,
}))

export const steps = computed(() => {
  const hasProject = workspace.projects.length > 0
  const hasCandidate = workspace.candidates.length > 0
  const hasFrozen = frozenCount.value > 0
  const d = deriveDone.value
  return [
    {
      key: 'project',
      title: '建一个项目',
      desc: '登记被验收的项目：名称、产品形态、行业。',
      done: hasProject,
      to: '/projects',
      action: '去建项目',
    },
    {
      key: 'candidate',
      title: '登记候选版本',
      desc: '填版本号 + SHA256。没有候选版本，后面所有证据都不成立。',
      done: hasCandidate,
      to: '/projects',
      action: '去登记',
    },
    {
      key: 'freeze',
      title: '冻结候选版本',
      desc: '冻结后才能派单取证；冻结后任何改动都要换新版本。',
      done: hasFrozen,
      to: '/projects',
      action: '去冻结',
    },
    {
      key: 'binding',
      title: '选标准包并裁剪',
      desc: '选企业标准/行业矩阵，逐条判「适用/不适用」，冻结绑定。',
      done: d.bound,
      to: '/binding',
      action: '去裁剪',
    },
    {
      key: 'dispatch',
      title: '派单',
      desc: '系统按适用条款生成检查清单，分给白盒/黑盒/探测器。',
      done: d.dispatched,
      to: '/dispatch',
      action: '去派单',
    },
    {
      key: 'task',
      title: '执行任务',
      desc: '按用户任务走一遍，卡住就是缺口——这一步最容易发现漏项。',
      done: d.taskRun,
      to: '/tasks',
      action: '去执行',
    },
    {
      key: 'finding',
      title: '处理缺口',
      desc: '开发修复并提交证据 → 换新候选 → 复验关闭。',
      done: d.finding,
      to: '/findings',
      action: '看缺口',
    },
    {
      key: 'sign',
      title: '过门禁、签字、导验收包',
      desc: 'P0 清零 + 证据齐套才能签字；签完导出 zip 归档。',
      done: d.gatePassed,
      to: '/gates',
      action: '看门禁',
    },
  ]
})

export const doneCount = computed(() => steps.value.filter((s) => s.done).length)

/**
 * 当前项目 ID：优先用户选中的 app.project，其次服务端返回的第一个项目。
 * 空字符串表示「当前没有可用项目」——调用方必须显式处理（不要退化成演示项目）。
 */
export function currentProjectId(preferred) {
  const want = String(preferred || '').trim()
  if (want && (workspace.projects || []).some((p) => p.id === want)) return want
  const first = (workspace.projects || [])[0]
  return first ? first.id : ''
}
