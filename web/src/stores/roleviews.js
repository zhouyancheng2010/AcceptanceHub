// 视角引擎：把"该由谁来看"变成规则，而不是每个检查项都乘以 16 个角色。
// 依据：docs/系统设计_行业功能任务矩阵_V0.1.md §十四 角色轴（R1..R8）
//       docs/扩展包_R9_R12_与开关规则_V0.1.md（R9–R13 跟随项目扩展包开关）
import { computed } from 'vue'
import { dispatches } from '@/data/tasks'

/** 核心包：恒开、不可关闭；没有它连"能用"都判不了 */
export const CORE_PACK = '核心'

/** 包的展示顺序；也是 normalizePacks 的输出顺序 */
export const PACK_ORDER = ['核心', 'R9合规', 'R10无障碍', 'R11平台生态', 'R12独立QA', 'R13维护迁移']

export const VIEWS = [
  { key: 'user', name: '用户', pack: '核心', desc: '我能不能完成这件事（含手机）' },
  { key: 'acceptor', name: '验收方', pack: '核心', desc: '我能不能凭这些证据签字' },
  { key: 'dev', name: '开发', pack: '核心', desc: '我改得动吗、会不会一改就崩' },
  { key: 'client', name: '甲方', pack: '核心', desc: '我花的钱解决了什么问题' },
  { key: 'bb', name: '黑盒', pack: '核心', desc: '需求里的功能是否可用' },
  { key: 'wb', name: '白盒', pack: '核心', desc: '实现是否与契约一致' },
  { key: 'red', name: '反对者', pack: '核心', desc: '这套东西凭什么可信' },
  { key: 'ops', name: '运维', pack: '核心', desc: '出事能不能恢复' },
  // 扩展包视角：包没启用时，这些视角不参与派单
  { key: 'compliance', name: '合规隐私', pack: 'R9合规', desc: '有没有权利这么做：告知同意、留存删除、共享、许可版权' },
  { key: 'a11y', name: '无障碍', pack: 'R10无障碍', desc: '键盘、焦点、对比度、读屏、色盲、缩放、动效是否可用' },
  { key: 'platform', name: '平台生态', pack: 'R11平台生态', desc: '签名与信任、安装卸载、杀软共存、托盘/服务注册、多 OS' },
  { key: 'qa', name: '独立QA', pack: 'R12独立QA', desc: '独立复核：抽样复跑、证据复算、环境独立性' },
  { key: 'dataSubject', name: '数据主体', pack: 'R9合规', desc: '我的数据我能不能查、改、删、导出、撤回同意' },
  { key: 'maintainer', name: '后续维护者', pack: 'R13维护迁移', desc: '接过来能不能读懂、跑起来、改了知道影响面' },
  { key: 'migration', name: '存量迁移', pack: 'R13维护迁移', desc: '老数据能否升级、断点续跑、回滚到旧版本' },
  { key: 'integrator', name: '集成方', pack: 'R11平台生态', desc: '按契约接入：OpenAPI、错误码、限流、回调、沙箱' },
]

/** 扩展包视角 → 包 id（原有 8 个视角都属于「核心」） */
export const VIEW_PACK = {
  compliance: 'R9合规',
  a11y: 'R10无障碍',
  platform: 'R11平台生态',
  qa: 'R12独立QA',
  dataSubject: 'R9合规',
  maintainer: 'R13维护迁移',
  migration: 'R13维护迁移',
  integrator: 'R11平台生态',
}

/** 非建造者视角：只有它们能给"可信度"提供独立证据 */
export const NON_BUILDER = ['user', 'acceptor', 'client', 'red', 'ops']

// 规则顺序 = 优先级。扩展包规则放最前面：数据主体/维护者/迁移/集成方与隐私、无障碍、平台、独立复核
// 都比通用规则更具体，同一检查项同时命中时，先归到它真正所属的包，避免被"导出/交付"这类泛词吃掉。
const RULES = [
  { re: /(数据主体|查阅|更正|删除|注销|导出我的|撤回|同意书|我的数据)/i, views: ['dataSubject', 'compliance'] },
  { re: /(交接|维护|可读性|README|冷启动|影响面|回滚|原作者)/i, views: ['maintainer'] },
  { re: /(迁移|升级|存量|历史数据|断点|幂等|多版本|老客户端)/i, views: ['migration', 'ops'] },
  { re: /(契约|OpenAPI|schema|错误码|限流|配额|幂等键|回调|沙箱|集成)/i, views: ['integrator', 'wb'] },
  { re: /(隐私|个人信息|授权|同意|脱敏|留存|许可|版权|共享|通报)/i, views: ['compliance'] },
  { re: /(无障碍|键盘|焦点|对比度|读屏|色盲|缩放|动效)/i, views: ['a11y'] },
  { re: /(签名|证书|信任|杀软|安全卫士|安装包|卸载|托盘|服务注册|多 ?OS|兼容)/i, views: ['platform', 'ops'] },
  { re: /(抽样|复现|复算|独立|自测|交叉复核|CI|覆盖率)/i, views: ['qa', 'acceptor'] },
  { re: /(鉴权|权限|越权|token|会话|CSRF|CORS|加密|脱敏|密钥|存储|XSS|注入)/i, views: ['red', 'wb'] },
  { re: /(备份|恢复|迁移|升级|回滚|磁盘|进程|服务|监控|告警|日志轮转)/i, views: ['ops', 'wb'] },
  { re: /(性能|并发|容量|超时|吞吐|P95)/i, views: ['ops', 'wb'] },
  { re: /(证据|台账|签字|豁免|快照|审计|自证|复现)/i, views: ['acceptor', 'red'] },
  { re: /(效果|达成|SLA|隐私|许可|版权|合同|承诺|指标)/i, views: ['client', 'acceptor'] },
  { re: /(导入|导出|交付|安装|卸载|离线)/i, views: ['ops', 'user'] },
  { re: /(文案|提示|空态|加载|错误|流程|入口|模式|导航|列表|分页|表单)/i, views: ['user', 'bb'] },
]

/**
 * 一个检查项需要哪些视角。默认取规则命中的前两条；
 * 没有命中 → 用户 + 黑盒（最基础的两条）。
 */
export function viewsFor(row) {
  const text = `${row?.check || ''} ${row?.method || ''} ${row?.verdict || ''}`
  for (const r of RULES) {
    if (r.re.test(text)) return r.views
  }
  return ['user', 'bb']
}

/** 视角所属的包；未知视角按核心处理（核心恒开，宁可多派不能漏派） */
export function packOfView(key) {
  return VIEWS.find((v) => v.key === key)?.pack || CORE_PACK
}

function text(row) {
  return `${row?.check || ''} ${row?.sev || ''}`
}

/** P0 判定与旧版 requiredViews 保持一致：sev=P0，或检查项文本里出现 P0/强制 */
function isP0(row) {
  return String(row?.sev || '').toUpperCase() === 'P0' || /P0|强制/.test(text(row))
}

/** P0 必须有一个非建造者视角；没有就补「反对者」（核心包，任何项目都启用） */
function ensureP0NonBuilder(row, views) {
  if (!isP0(row)) return views
  if (views.some((x) => NON_BUILDER.includes(x))) return views
  return [...views, 'red']
}

/** 旧接口（不感知扩展包）：P0 补反对者，P1/P2 只给 1 个视角 */
export function requiredViews(row) {
  const v = viewsFor(row)
  if (isP0(row)) return ensureP0NonBuilder(row, v)
  return v.slice(0, 1)
}

/**
 * 把任意来源的包列表收敛成合法列表：
 * - 只认 6 个已知包 id；旧项目的 `PACK-CORP-1.0.0` 之类标准包 id 会被忽略
 * - 「核心」恒开，缺失自动补上
 * - 输出顺序固定为 PACK_ORDER，界面文案稳定
 */
export function normalizePacks(packs) {
  const raw = Array.isArray(packs) ? packs : typeof packs === 'string' ? [packs] : []
  const set = new Set()
  for (const p of raw) {
    const id = String(p ?? '').trim()
    if (PACK_ORDER.includes(id)) set.add(id)
  }
  if (!set.has(CORE_PACK)) set.add(CORE_PACK)
  return PACK_ORDER.filter((p) => set.has(p))
}

/**
 * 从项目记录推导启用的扩展包。
 *
 * 与并行落地的 web/src/stores/rolepacks.js（isPackEnabled / enabledPacks）口径一致：
 * 核心恒开、未知包 id 忽略、其余以 `project.packs` 这个持久化字段为准。
 * 这里刻意不 import 它，只读字段本身：
 * - roleviews 不新增构建期硬依赖（rolepacks 缺失时本文件仍可独立构建）；
 * - `packs` 缺失 / 非数组 / 空 / 混入旧标准包 id（如 PACK-CORP-1.0.0）→ 一律降级为「仅核心」；
 *   即便 rolepacks.js 缺失或异常，派单页也只显示核心包，不会白屏。
 */
export function enabledPacksOf(project) {
  try {
    return normalizePacks(project && project.packs)
  } catch {
    return [CORE_PACK]
  }
}

/**
 * 项目视角：先按关键词得到候选视角，再按项目扩展包开关过滤。
 * - 核心包视角（user/acceptor/dev/client/bb/wb/red/ops）永远保留
 * - 命中的视角全在未启用包 → 回退到核心的两个基础视角（用户 + 黑盒）
 * - P0 仍按旧规则补「反对者」，保证 P0 至少有一个非建造者视角
 */
export function viewsForProject(row, packs) {
  try {
    const enabled = normalizePacks(packs)
    const hits = viewsFor(row).filter((k) => enabled.includes(packOfView(k)))
    const base = hits.length ? hits : ['user', 'bb']
    return ensureP0NonBuilder(row, base)
  } catch {
    // 任何来源异常（packs 结构脏、row 缺字段、包定义缺失）都降级为最基础的两条，绝不白屏
    return ['user', 'bb']
  }
}

/** 视角覆盖统计：只统计本项目已启用包的视角 */
export function coverageFor(packs = [CORE_PACK]) {
  const enabled = normalizePacks(packs)
  return VIEWS.filter((v) => enabled.includes(v.pack)).map((v) => {
    const items = dispatches.filter((d) => viewsForProject(d, enabled).includes(v.key))
    const done = items.filter((d) => d.status === '已回填' && d.evidence && d.evidence !== '—')
    return {
      ...v,
      applicable: items.length,
      done: done.length,
      rate: items.length ? Math.round((done.length / items.length) * 100) : 100,
    }
  })
}

/** 兼容旧调用：等价于"只有核心包"的项目 */
export const viewCoverage = computed(() => coverageFor([CORE_PACK]))

/** 全局必选项：不按项展开，一次交付跑一遍 */
export const GLOBAL_VIEW_TASKS = [
  { key: 'red', title: '反对者：证明这套证据不足以签字', output: '3 条"为什么不能信"的具体理由 + 证据', blocking: true },
  { key: 'acceptor', title: '验收方：台账能否支撑签字', output: '逐项指出缺证据/自证/无法复现的条目', blocking: true },
  { key: 'user', title: '用户：能否从零完成主任务', output: '主任务录制 + 卡点清单（含手机）', blocking: true },
  { key: 'client', title: '甲方：效果与承诺是否兑现', output: '指标 vs 承诺对照 + 未证明项', blocking: false },
]

/** 给派单用的总览：视角任务总量（用于判断"是否会泛滥"），第二参为项目启用的包 */
export function dispatchLoad(list = dispatches, packs = [CORE_PACK]) {
  const enabled = normalizePacks(packs)
  const perItem = list.reduce((n, d) => n + viewsForProject(d, enabled).length, 0)
  return {
    items: list.length,
    viewTasks: perItem,
    globalTasks: GLOBAL_VIEW_TASKS.length,
    total: perItem + GLOBAL_VIEW_TASKS.length,
  }
}
