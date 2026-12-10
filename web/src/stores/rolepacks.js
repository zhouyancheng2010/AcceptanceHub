// 扩展包（R9–R13）与「按项目开关」引擎。
// 设计要点：不搞一刀切——核心包恒开，其余包由「项目事实」命中即推荐启用，
// 最终以 project.packs 为准（用户可以覆盖推荐值，关掉不相关的包，避免 P0 泛滥）。
// 本文件只有纯数据 + 纯函数，不 import 任何 store，方便被 workspace / 视图复用。

/** 核心包 ID：任何项目恒开且不可关闭 */
export const CORE_PACK = '核心'

/** 6 个扩展包：id 与 docs/通用角色能力矩阵_V0.1.csv 的 pack 字段一致 */
export const PACKS = [
  { id: '核心', name: '核心包', desc: '所有项目必开', trigger: 'always' },
  { id: '合规与隐私', name: 'R9 合规与隐私', trigger: '任一：个人信息 / 抓包解密 / 公网共享 / 敏感数据 / 装证书' },
  { id: '无障碍', name: 'R10 无障碍', trigger: '任一：面向公众 / 政企采购 / 有读屏或色盲要求' },
  { id: '平台生态', name: 'R11 平台与生态', trigger: '任一：有安装包 / 装证书 / 注册服务 / 多 OS' },
  { id: '独立QA', name: 'R12 独立 QA', trigger: '任一：对外交付 / 有验收签字 / 声称"自测通过"' },
  { id: '维护迁移', name: 'R13 维护与迁移', desc: '代码要能交接，数据要能升级回滚', trigger: '任一：有存量数据 / 需交接给他人 / 长期维护 / 多版本共存' },
]

/**
 * 事实清单（新建对话框里逐项勾选）。
 * 前 11 项是给用户勾的；hasInstaller / publicFacing / registeredService / selfTestClaim
 * 由项目形态、接入方式在 workspace.projectFacts 里推导（或在后续接口里补齐），
 * 因此同样参与推荐，只是不占勾选框。
 */
export const FACTS = [
  { id: 'hasPersonalData', label: '处理个人信息', hint: '姓名/手机号/账号/照片等' },
  { id: 'hasCapture', label: '抓包或解密', hint: '抓通信内容或解密流量' },
  { id: 'publicNet', label: '走公网或对外共享', hint: '公网可访问 / 分享给第三方' },
  { id: 'sensitiveData', label: '敏感数据（人脸·位置·健康）', hint: '生物特征、位置轨迹、健康数据' },
  { id: 'installsCert', label: '随包装证书', hint: '安装根证书 / 自签名证书' },
  { id: 'needsA11y', label: '需无障碍', hint: '读屏、色盲、键盘可达、200% 缩放' },
  { id: 'multiOS', label: '有多 OS', hint: 'Windows / macOS / Linux 多端发布' },
  { id: 'externalDelivery', label: '对外交付需签字', hint: '客户验收签字 / 交付第三方' },
  { id: 'hasLegacyData', label: '有存量数据/历史版本', hint: '历史库、旧版本数据需要升级' },
  { id: 'needsHandover', label: '要交接或长期维护', hint: '交接给他人 / 长期有人维护' },
  { id: 'multiVersion', label: '多版本共存', hint: '老客户端 / 多个版本并行' },
]

/** 事实 ID → 中文短名（用于推荐理由、审计文本） */
export const FACT_LABELS = {
  hasPersonalData: '处理个人信息',
  hasCapture: '抓包或解密',
  publicNet: '走公网或对外共享',
  sensitiveData: '敏感数据',
  installsCert: '随包装证书',
  needsA11y: '需无障碍',
  multiOS: '有多 OS',
  externalDelivery: '对外交付需签字',
  hasLegacyData: '有存量数据/历史版本',
  needsHandover: '要交接或长期维护',
  multiVersion: '多版本共存',
  hasInstaller: '有安装包',
  publicFacing: '面向公众',
  govProcurement: '政企采购',
  registeredService: '注册服务或托盘',
  selfTestClaim: '声称"自测通过"',
}

/** 事实 → 包 的触发规则：任一命中即推荐启用（核心包不走规则，恒开） */
export const PACK_FACT_RULES = {
  '核心': [],
  '合规与隐私': [
    { fact: 'hasPersonalData', label: '处理个人信息' },
    { fact: 'hasCapture', label: '抓包或解密' },
    { fact: 'publicNet', label: '走公网或对外共享' },
    { fact: 'sensitiveData', label: '敏感数据（人脸/位置/健康）' },
    { fact: 'installsCert', label: '随包装证书' },
  ],
  '无障碍': [
    { fact: 'needsA11y', label: '有读屏或色盲要求' },
    { fact: 'publicFacing', label: '面向公众' },
    { fact: 'govProcurement', label: '政企采购' },
  ],
  '平台生态': [
    { fact: 'hasInstaller', label: '有安装包' },
    { fact: 'installsCert', label: '随包装证书' },
    { fact: 'registeredService', label: '注册服务或托盘' },
    { fact: 'multiOS', label: '有多 OS' },
  ],
  '独立QA': [
    { fact: 'externalDelivery', label: '对外交付 / 需验收签字' },
    { fact: 'selfTestClaim', label: '声称"自测通过"' },
  ],
  '维护迁移': [
    { fact: 'hasLegacyData', label: '有存量数据 / 历史版本' },
    { fact: 'needsHandover', label: '要交接或长期维护' },
    { fact: 'multiVersion', label: '多版本共存 / 老客户端' },
  ],
}

function safeFacts(facts) {
  return facts && typeof facts === 'object' ? facts : {}
}

/**
 * 事实 → 推荐包（纯函数）。
 * @param {object} facts 见 FACTS / FACT_LABELS
 * @returns {{enabled: string[], reasons: Record<string, string[]>}} reasons 为该包命中的事实说明
 */
export function recommendPacks(facts) {
  const f = safeFacts(facts)
  const enabled = [CORE_PACK]
  const reasons = { [CORE_PACK]: ['所有项目必开'] }
  for (const p of PACKS) {
    if (p.id === CORE_PACK) continue
    const hits = (PACK_FACT_RULES[p.id] || []).filter((r) => !!f[r.fact])
    if (!hits.length) continue
    enabled.push(p.id)
    reasons[p.id] = hits.map((r) => r.label)
  }
  return { enabled, reasons }
}

/** 某个包是否启用：核心恒 true；其余以 project.packs 为准（未登记则视为未启用） */
export function isPackEnabled(project, packId) {
  if (!packId) return false
  if (packId === CORE_PACK) return true
  if (!PACKS.some((p) => p.id === packId)) return false
  const list = Array.isArray(project?.packs) ? project.packs : []
  return list.includes(packId)
}

/** 项目当前启用的包（按 PACKS 声明顺序返回包对象数组，核心永远排第一） */
export function enabledPacks(project) {
  return PACKS.filter((p) => isPackEnabled(project, p.id))
}

/** 包短名：核心 → 核心，合规与隐私 → R9（列表标签用） */
export function packShort(packId) {
  const m = String(packId || '').match(/^R\d+/)
  if (m) return m[0]
  if (packId === CORE_PACK) return '核心'
  return String(packId || '—')
}

/** 按 id 取包定义；未知 id 返回 null（视图需降级显示，不要抛错） */
export function packById(packId) {
  return PACKS.find((p) => p.id === packId) || null
}

/**
 * 规范化用户勾选的包：只保留已知 id、去重、核心补到最前。
 * 用于写入项目前兜底，避免脏数据（旧包被下线、拼写错误）写进项目记录。
 */
export function normalizePacks(ids) {
  const list = Array.isArray(ids) ? ids : []
  const picked = PACKS.map((p) => p.id).filter((id) => id === CORE_PACK || list.includes(id))
  return picked.length ? picked : [CORE_PACK]
}

// 兼容旧数据：历史上包名带 R 前缀（R9合规/R10无障碍/R11平台生态/R12独立QA/R13维护迁移）
// 现在统一去掉前缀，避免与角色 R1..R16 混淆。读到旧值时自动映射。
export const LEGACY_PACK_ALIAS = {
  'R9合规': '合规与隐私',
  'R10无障碍': '无障碍',
  'R11平台生态': '平台生态',
  'R12独立QA': '独立QA',
  'R13维护迁移': '维护迁移',
}

export function normalizePackId(id) {
  const v = String(id || '').trim()
  return LEGACY_PACK_ALIAS[v] || v
}
