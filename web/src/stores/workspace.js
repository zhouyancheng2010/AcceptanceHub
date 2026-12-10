// 工作区：第一份"真能存住"的业务数据（项目 / 候选版本）。
// 其余记录（缺口、任务、门禁…）仍是演示数据，直到后端接入——这里不假装能存。
import { computed, reactive } from 'vue'
import { projects as seedProjects, candidates as seedCandidates, findings } from '@/data/mock'
import { dispatches, tasks } from '@/data/tasks'
import { CORE_PACK, normalizePacks, recommendPacks } from '@/stores/rolepacks'

const KEY = 'ah.workspace.v1'

function clone(v) {
  return JSON.parse(JSON.stringify(v))
}

function load() {
  try {
    const raw = localStorage.getItem(KEY)
    if (!raw) return null
    const obj = JSON.parse(raw)
    if (!obj || !Array.isArray(obj.projects)) return null
    return obj
  } catch {
    return null
  }
}

const saved = load()

export const workspace = reactive({
  projects: saved ? saved.projects : clone(seedProjects),
  candidates: saved ? saved.candidates : clone(seedCandidates),
  startedAt: saved?.startedAt || '',
  updatedAt: saved?.updatedAt || '',
  // 是否使用过演示数据（决定工作台提示语）
  fromSeed: saved ? !!saved.fromSeed : true,
})

// 旧项目没有 packs 字段：按已知事实补一次推荐值（核心恒开），不覆盖已有选择
backfillProjectPacks()

export function persist() {
  workspace.updatedAt = new Date().toISOString()
  localStorage.setItem(
    KEY,
    JSON.stringify({
      projects: workspace.projects,
      candidates: workspace.candidates,
      startedAt: workspace.startedAt,
      updatedAt: workspace.updatedAt,
      fromSeed: workspace.fromSeed,
    }),
  )
}

let seq = 0
function nextId(prefix) {
  seq += 1
  return `${prefix}-${Date.now().toString(36).slice(-4)}${seq}`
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

export function addProject({
  name, kind, form, industry = '', owner, capabilities = [], accessModes = [], unverifiable = '',
  packs = [CORE_PACK], baseline = [], deploy,
}) {
  const p = {
    id: nextId('P'),
    name: name || '未命名项目',
    kind: kind || '',
    // form = 产品形态（形态基线按它匹配）；行业单列在 industry，兼容旧数据里 form 存行业的情况
    form: form || '',
    industry: industry || '',
    owner: owner || '',
    stage: '规划中',
    candidate: '—',
    score: 0,
    coverage: 0,
    p0: 0,
    blocking: false,
    note: '尚未接入体检',
    accessModes: (accessModes || []).slice(),
    unverifiable: unverifiable || '',
    // 通用角色能力矩阵中的能力 ID 列表（P0 为主，允许后续手工调整）
    capabilities: normalizeCapabilities(capabilities),
    // 扩展包开关（核心恒开，其余为用户最终选择，可覆盖推荐值）
    packs: normalizePacks(packs),
    // 形态基线的已勾选项（form-baseline.json 的 item.id 数组）
    baseline: normalizeBaselineIds(baseline),
    // 部署登记：服务端部署形态的入口命令/镜像/路径/端口/地址（缺字段降级为 ''）
    deploy: normalizeDeploy(deploy),
  }
  workspace.projects.push(p)
  workspace.fromSeed = false
  persist()
  return p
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
  { id: 'WIN-01', form: 'Windows桌面', name: '安装、升级、卸载可回滚', level: '必备', default: true,
    why: '桌面端必须能被普通用户装上并卸干净；卸载残留会让下一版本升级失败。',
    judge: '安装 → 使用 → 卸载 → 再安装：检查安装目录、注册表、服务、开始菜单与快捷方式残留。',
    evidence: '安装/卸载前后目录与注册表快照、卸载日志、重装成功记录。' },
  { id: 'WIN-02', form: 'Windows桌面', name: '异常退出后可恢复', level: '必备', default: true,
    why: '桌面程序崩溃或断电后若丢数据，用户会直接判定不可用。',
    judge: '任务执行中强杀进程/断电，重启后检查未完成数据与恢复提示。',
    evidence: '崩溃转储、重启恢复截图、数据一致性校验结果。' },
  { id: 'WIN-03', form: 'Windows桌面', name: '核心路径离线可用', level: '推荐', default: false,
    why: '桌面端常见内网/弱网环境，核心功能不应依赖随时在线。',
    judge: '断网后启动并走完主流程，检查离线提示与本地缓存。',
    evidence: '断网操作录屏/截图、离线缓存文件清单。' },
  { id: 'WIN-04', form: 'Windows桌面', name: '多显示器与高 DPI 适配', level: '可选', default: false,
    why: '办公机常见 125%/150% 缩放与双屏，错位会直接影响可用性。',
    judge: '在 100%/150% 缩放、单屏/双屏下检查窗口位置与文字裁切。',
    evidence: '各缩放比例截图、窗口坐标与尺寸记录。' },

  { id: 'WEB-01', form: 'Web后台', name: '登录态与权限拦截', level: '必备', default: true,
    why: '后台页面天然按角色分工，越权可见/可操作是最常见的形态缺口。',
    judge: '用低权限账号直接访问高权限路由与接口，检查前端隐藏与服务端拦截。',
    evidence: '不同角色截图、越权请求响应（403/401）、路由守卫日志。' },
  { id: 'WEB-02', form: 'Web后台', name: '列表分页、筛选与空态', level: '必备', default: true,
    why: '后台以列表为主界面，数据量一大就会出现翻页丢筛选、空态无引导。',
    judge: '造 0 条/1 条/多页数据，验证分页、筛选、排序、空态与错误态。',
    evidence: '各状态截图、分页参数与接口响应。' },
  { id: 'WEB-03', form: 'Web后台', name: '关键操作可审计', level: '推荐', default: false,
    why: '后台的增删改必须能追溯到人，否则出问题无法定责。',
    judge: '执行新建/修改/删除，检查审计日志的记录人、时间、对象与结果。',
    evidence: '审计页截图、日志导出文件。' },
  { id: 'WEB-04', form: 'Web后台', name: '深链刷新不丢状态', level: '可选', default: false,
    why: '后台常用链接直接分享，刷新后筛选/页签丢失会显著降低效率。',
    judge: '在筛选/详情页直接刷新与粘贴链接，检查查询参数与页签恢复。',
    evidence: '刷新前后 URL 与页面状态截图。' },

  { id: 'API-01', form: '服务端API', name: '鉴权与越权拦截', level: '必备', default: true,
    why: 'API 没有界面兜底，鉴权一旦缺失就是直接的数据泄露。',
    judge: '无 token、过期 token、他人资源 ID 三类请求逐接口验证。',
    evidence: '请求/响应报文、状态码、越权用例清单。' },
  { id: 'API-02', form: '服务端API', name: '错误码与幂等', level: '必备', default: true,
    why: '调用方靠错误码分支处理；重复提交没有幂等会造成脏数据。',
    judge: '构造参数缺失/类型错误/重复提交，检查错误码、提示与数据条数。',
    evidence: '接口响应样例、重复提交前后数据快照。' },
  { id: 'API-03', form: '服务端API', name: '限流与超时', level: '推荐', default: false,
    why: '没有限流和超时的 API 在异常流量下会整体拖垮。',
    judge: '压测超过阈值，检查限流响应与慢依赖超时后的降级。',
    evidence: '压测报告、限流/超时响应样例、监控曲线。' },
  { id: 'API-04', form: '服务端API', name: '版本兼容与弃用策略', level: '可选', default: false,
    why: '接口一改就断老客户端，是服务端形态最常见的交付事故。',
    judge: '用旧版本参数调用新接口，检查兼容层与弃用告警。',
    evidence: '兼容性测试用例、弃用公告与版本路由配置。' },

  { id: 'APP-01', form: '移动App', name: '弱网与断网提示', level: '必备', default: true,
    why: '移动端网络随时变化，无提示的转圈会被用户当成死机。',
    judge: '模拟 2G/断网/超时，检查加载态、失败提示与重试入口。',
    evidence: '弱网工具配置、各状态截图/录屏。' },
  { id: 'APP-02', form: '移动App', name: '权限申请与拒绝降级', level: '必备', default: true,
    why: '相机/存储/通知被拒绝后若直接崩溃，主流程就走不下去。',
    judge: '首次申请、拒绝、永久拒绝三种情况分别走主流程。',
    evidence: '系统权限弹窗截图、拒绝后的页面表现。' },
  { id: 'APP-03', form: '移动App', name: '前后台切换状态保持', level: '推荐', default: false,
    why: '移动端随时被切走，回来丢表单会让用户重复劳动。',
    judge: '填写一半切后台/锁屏再回来，检查表单与登录态。',
    evidence: '切换前后截图、进程被回收后的恢复记录。' },
  { id: 'APP-04', form: '移动App', name: '深色模式与字号适配', level: '可选', default: false,
    why: '系统级深色模式与大字体会暴露写死颜色和固定高度的问题。',
    judge: '切换深色模式、放大系统字号，检查对比度与文字截断。',
    evidence: '各模式截图、对比度检测结果。' },

  { id: 'CLI-01', form: 'CLI工具', name: '无网络可完成核心任务', level: '必备', default: true,
    why: 'CLI 工具常在服务器/内网使用，联网依赖会把简单任务变复杂。',
    judge: '全程断网启动并完成一次完整任务，检查是否有隐藏联网请求。',
    evidence: '断网环境录屏、抓包记录。' },
  { id: 'CLI-02', form: 'CLI工具', name: '退出码与错误输出可判定', level: '必备', default: true,
    why: 'CLI 要被脚本调用，退出码不稳就无法自动化。',
    judge: '成功/参数错误/权限不足/依赖缺失四类场景检查退出码与 stderr。',
    evidence: '命令与输出样例、退出码记录。' },
  { id: 'CLI-03', form: 'CLI工具', name: '配置与输出格式稳定', level: '推荐', default: false,
    why: '配置文件与 stdout 是事实接口，随意改动会打断下游流水线。',
    judge: '用旧配置/旧参数运行新版本，检查兼容与弃用提示。',
    evidence: '样本配置、输出对比、兼容性说明。' },
  { id: 'CLI-04', form: 'CLI工具', name: '帮助与补全可用', level: '可选', default: false,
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

export function removeProject(id) {
  const i = workspace.projects.findIndex((p) => p.id === id)
  if (i < 0) return false
  const [p] = workspace.projects.splice(i, 1)
  // 连带删除其候选版本（记录下标，撤销时插回原位置）
  const removed = []
  for (let k = workspace.candidates.length - 1; k >= 0; k--) {
    if (workspace.candidates[k].project === id) {
      removed.unshift({ item: workspace.candidates.splice(k, 1)[0], index: k })
    }
  }
  workspace.fromSeed = false
  persist()
  setUndo('project', `删除项目「${p.name}」`, { project: p, index: i, candidates: removed })
  return true
}

// ---------------- 复制为模板 / 撤销 ----------------
export const UNDO_TTL_MS = 30000

/** 最近一次可撤销操作（只保留 1 次，30 秒内有效，不持久化） */
export const undoBuffer = {
  action: '',
  label: '',
  at: 0,
  payload: null,
}

function setUndo(action, label, payload) {
  undoBuffer.action = action
  undoBuffer.label = label
  undoBuffer.at = Date.now()
  undoBuffer.payload = payload
}

function clearUndo() {
  undoBuffer.action = ''
  undoBuffer.label = ''
  undoBuffer.at = 0
  undoBuffer.payload = null
}

/** 以现有项目为模板复制一个新项目；withCandidates 时连同候选版本一起复制 */
export function cloneProject(id, { name, withCandidates = true } = {}) {
  const src = workspace.projects.find((p) => p.id === id)
  if (!src) return null
  const title = (name && String(name).trim()) || `${src.name} - 副本`
  const p = {
    id: nextId('P'),
    name: title,
    kind: src.kind,
    form: src.form,
    industry: src.industry || '',
    owner: src.owner,
    stage: '规划中',
    candidate: '—',
    score: 0,
    coverage: 0,
    p0: 0,
    blocking: false,
    note: `复制自 ${src.name}`,
    // 模板复制时一并带走已选能力与扩展包开关，避免复制后能力清单/包被清零
    capabilities: Array.isArray(src.capabilities) ? [...src.capabilities] : [],
    packs: normalizePacks(src.packs),
    // 模板复制时基线勾选一并带走；形态沿用源项目的 form/kind
    baseline: normalizeBaselineIds(src.baseline),
    // 部署登记也一并带走（同一套现场通常复用同一入口命令与路径）
    deploy: normalizeDeploy(src.deploy),
  }
  workspace.projects.push(p)
  if (withCandidates) {
    const source = workspace.candidates.filter((c) => c.project === src.id)
    for (const c of source) {
      workspace.candidates.push({
        id: nextId('C'),
        project: p.id,
        version: c.version,
        status: '草稿',
        sha: c.sha,
        builtAt: c.builtAt,
        env: c.env,
        note: `复制自 ${src.name}${c.note ? '；' + c.note : ''}`,
      })
    }
  }
  workspace.fromSeed = false
  persist()
  return p
}

/** 撤销最近一次删除项目 / 作废候选；返回 { ok, message } */
export function undoLast() {
  if (!undoBuffer.action || !undoBuffer.payload) {
    return { ok: false, message: '没有可撤销的操作' }
  }
  if (Date.now() - undoBuffer.at > UNDO_TTL_MS) {
    clearUndo()
    return { ok: false, message: '撤销已超时（超过 30 秒）' }
  }
  const { action, label, payload } = undoBuffer
  if (action === 'project') {
    if (workspace.projects.some((p) => p.id === payload.project.id)) {
      clearUndo()
      return { ok: false, message: '项目已存在，无法撤销' }
    }
    const at = Math.min(Math.max(payload.index, 0), workspace.projects.length)
    workspace.projects.splice(at, 0, payload.project)
    for (const { item, index } of payload.candidates) {
      if (workspace.candidates.some((c) => c.id === item.id)) continue
      const ci = Math.min(Math.max(index, 0), workspace.candidates.length)
      workspace.candidates.splice(ci, 0, item)
    }
  } else if (action === 'candidate') {
    if (workspace.candidates.some((c) => c.id === payload.candidate.id)) {
      clearUndo()
      return { ok: false, message: '候选版本已存在，无法撤销' }
    }
    const at = Math.min(Math.max(payload.index, 0), workspace.candidates.length)
    workspace.candidates.splice(at, 0, payload.candidate)
  } else if (action === 'supersede') {
    const c = workspace.candidates.find((x) => x.id === payload.candidate.id)
    if (!c) {
      clearUndo()
      return { ok: false, message: '候选版本不存在，无法撤销' }
    }
    c.status = payload.prevStatus
    c.note = payload.prevNote
    const cur = workspace.candidates.indexOf(c)
    if (cur >= 0) workspace.candidates.splice(cur, 1)
    const at = Math.min(Math.max(payload.index, 0), workspace.candidates.length)
    workspace.candidates.splice(at, 0, c)
  } else {
    clearUndo()
    return { ok: false, message: '没有可撤销的操作' }
  }
  workspace.fromSeed = false
  persist()
  clearUndo()
  return { ok: true, message: `已撤销：${label}` }
}

// ---------------- 候选版本 ----------------
export function addCandidate({ project, version, sha, env, note }) {
  const exists = workspace.candidates.some(
    (c) => c.project === project && c.version === version,
  )
  if (exists) return { ok: false, message: '该项目下已存在同名版本号' }
  const c = {
    id: nextId('C'),
    project,
    version: version || '0.1.0',
    status: '草稿',
    sha: sha || '（未登记）',
    builtAt: new Date().toLocaleString('zh-CN', { hour12: false }).replace(/\//g, '-'),
    env: env || '—',
    note: note || '',
  }
  workspace.candidates.push(c)
  // 同步项目上的"当前候选"
  const p = workspace.projects.find((x) => x.id === project)
  if (p) p.candidate = c.version
  workspace.fromSeed = false
  persist()
  return { ok: true, candidate: c }
}

export function freezeCandidate(id) {
  const c = workspace.candidates.find((x) => x.id === id)
  if (!c) return false
  if (c.sha === '（未登记）' || !c.sha) return { ok: false, message: '没有登记 SHA256，不能冻结候选版本' }
  c.status = '冻结'
  persist()
  return { ok: true }
}

export function removeCandidate(id) {
  const i = workspace.candidates.findIndex((c) => c.id === id)
  if (i < 0) return false
  const [c] = workspace.candidates.splice(i, 1)
  if (c.status === '冻结') {
    // 冻结过的候选不物理删除，只标记被取代（证据锚点不能消失）
    const prevStatus = c.status
    const prevNote = c.note
    c.status = '被取代'
    c.note = (c.note ? c.note + '；' : '') + '已作废（保留审计痕迹）'
    workspace.candidates.push(c)
    persist()
    setUndo('supersede', `作废候选版本「${c.version}」（标记被取代）`, {
      candidate: c,
      index: i,
      prevStatus,
      prevNote,
    })
    return 'superseded'
  }
  workspace.fromSeed = false
  persist()
  setUndo('candidate', `作废候选版本「${c.version}」`, { candidate: c, index: i })
  return true
}

// ---------------- 清空 / 重置 ----------------
export function resetToDemo() {
  workspace.projects.splice(0, workspace.projects.length, ...clone(seedProjects))
  workspace.candidates.splice(0, workspace.candidates.length, ...clone(seedCandidates))
  workspace.fromSeed = true
  workspace.startedAt = ''
  clearUndo()
  backfillProjectPacks()
  backfillProjectDeploy()
  persist()
}

export function clearAll() {
  workspace.projects.splice(0, workspace.projects.length)
  workspace.candidates.splice(0, workspace.candidates.length)
  workspace.fromSeed = false
  workspace.startedAt = ''
  clearUndo()
  persist()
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
