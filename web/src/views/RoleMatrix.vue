<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>通用角色能力矩阵（R1–R12 · 5 个包）</b>
        <span class="sub">{{ packSub }}</span>
        <span class="right">
          <template v-if="pack === ALL">
            <el-tag size="small" effect="plain">定义 {{ kpi.defined }}</el-tag>
            <el-tag v-if="kpi.na" size="small" type="info" effect="plain">不适用 {{ kpi.na }}</el-tag>
            <el-tag size="small" type="danger" effect="plain">P0 {{ kpi.p0 }}</el-tag>
            <el-tag size="small" type="warning" effect="plain">P1 {{ kpi.p1 }}</el-tag>
            <el-tag size="small" :type="kpi.holes ? 'info' : 'success'" effect="plain">
              结构空洞 {{ kpi.holes }} 格
            </el-tag>
          </template>
          <template v-else>
            <el-tag size="small" effect="plain">总 {{ kpi.total }}</el-tag>
            <el-tag size="small" effect="plain">定义 {{ kpi.defined == null ? '—' : kpi.defined }}</el-tag>
            <el-tag v-if="kpi.na != null" size="small" type="info" effect="plain">不适用 {{ kpi.na }}</el-tag>
            <el-tag size="small" type="danger" effect="plain">P0 {{ kpi.p0 == null ? '—' : kpi.p0 }}</el-tag>
            <el-tag v-if="kpi.missing" size="small" type="warning" effect="plain">该包统计暂缺</el-tag>
          </template>
        </span>
      </div>

      <div class="pack-row">
        <span class="pack-label">包</span>
        <el-radio-group v-model="pack" size="small">
          <el-radio-button :value="ALL">全部 {{ items.length }}</el-radio-button>
          <el-radio-button v-for="p in PACKS" :key="p.key" :value="p.key">
            {{ p.key }} {{ packCounts[p.key] }}
          </el-radio-button>
        </el-radio-group>
        <span class="hint">默认「全部」；扩展包按项目开关启用</span>
      </div>

      <el-alert
        type="info" :closable="false" show-icon style="margin-bottom: 12px"
        title="怎么用：先按角色看「这个角色该有什么」，再按能力域看「这个域各角色分工」；灰格 = 该角色在该域尚未定义能力（不是不重要，是还没写）"
      >
        <span class="pack-explain">
          R9/R10/R11/R12 是扩展包，按项目开关启用；<b>没开不代表不重要，代表该项目不涉及</b>。
          选中某个包时，明细、KPI 与热力网格数字都按该包重算；缺 <code>pack</code> 字段的条目一律按「核心」处理。
        </span>
      </el-alert>

      <div class="hint" style="margin: 0 2px 8px">
        热力网格口径：{{ scopeLabel }}（{{ scopedItems.length }} 条）；格内数字 = 已定义能力条数，「—」= 已裁决不适用，「·」= 未定义
      </div>

      <div class="heat">
        <div class="heat-head" :style="{ gridTemplateColumns: heatCols }">
          <span class="heat-corner">角色 \ 能力域</span>
          <span v-for="d in domains" :key="d" class="heat-col">{{ d }}</span>
          <span class="heat-sum">合计</span>
        </div>
        <div v-for="r in roles" :key="r" class="heat-row" :style="{ gridTemplateColumns: heatCols }">
          <span class="heat-role">{{ r }}</span>
          <span
            v-for="d in domains"
            :key="d"
            class="heat-cell"
            :class="cellClass(r, d)"
            :title="cellTitle(r, d)"
            @click="pick(r, d)"
          >{{ cellText(r, d) }}</span>
          <span class="heat-sum">{{ roleTotal(r) }}</span>
        </div>
      </div>

      <div class="row" style="margin: 12px 0; flex-wrap: wrap">
        <el-select v-model="role" placeholder="角色" size="small" clearable style="width: 160px">
          <el-option v-for="r in roles" :key="r" :label="r" :value="r" />
        </el-select>
        <el-select v-model="domain" placeholder="能力域" size="small" clearable style="width: 140px">
          <el-option v-for="d in domains" :key="d" :label="d" :value="d" />
        </el-select>
        <el-select v-model="level" placeholder="级别" size="small" clearable style="width: 100px">
          <el-option v-for="l in ['P0', 'P1', 'P2', '不适用']" :key="l" :label="l" :value="l" />
        </el-select>
        <el-input v-model="kw" placeholder="搜能力 / 证据要求" size="small" clearable style="width: 220px" />
        <span class="spacer"></span>
        <span class="hint">命中 {{ filtered.length }} 条</span>
      </div>

      <el-table :data="paged" size="small" :empty-text="emptyText" @row-click="open" style="cursor: pointer">
        <el-table-column prop="id" label="能力ID" width="100" class-name="mono muted" />
        <el-table-column prop="role" label="角色" width="120" />
        <el-table-column prop="domain" label="能力域" width="110" />
        <el-table-column label="包" width="110">
          <template #default="{ row }">
            <el-tag size="small" :type="packTagType(row.pack)" effect="plain">{{ row.pack }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="name" label="能力条目" min-width="300" show-overflow-tooltip />
        <el-table-column label="级别" width="76">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === 'P0' ? 'danger' : row.level === 'P1' ? 'warning' : row.level === '不适用' ? 'info' : 'info'" effect="plain" :style="row.level === '不适用' ? 'opacity:.6' : ''">
              {{ row.level }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="method" label="判定" width="70" />
        <el-table-column prop="evidence" label="证据要求" min-width="220" show-overflow-tooltip />
        <el-table-column prop="scope" label="适用范围" width="100" />
      </el-table>

      <div class="pager">
        <span class="hint">第 {{ page }} / {{ pageCount }} 页 · 共 {{ filtered.length }} 条</span>
        <el-pagination v-model:current-page="page" :page-size="size" :total="filtered.length"
          layout="prev, pager, next" small background />
      </div>
    </div>

    <el-drawer v-model="drawer" :title="cur ? cur.id + ' · ' + cur.role : ''" size="520px">
      <template v-if="cur">
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="包">{{ cur.pack }}</el-descriptions-item>
          <el-descriptions-item label="能力域">{{ cur.domain }}</el-descriptions-item>
          <el-descriptions-item label="能力条目">{{ cur.name }}</el-descriptions-item>
          <el-descriptions-item label="级别">{{ cur.level }}</el-descriptions-item>
          <el-descriptions-item label="判定方式">{{ cur.method }}</el-descriptions-item>
          <el-descriptions-item label="证据要求">{{ cur.evidence }}</el-descriptions-item>
          <el-descriptions-item label="适用范围">{{ cur.scope || '通用' }}</el-descriptions-item>
          <el-descriptions-item label="备注">{{ cur.note || '—' }}</el-descriptions-item>
        </el-descriptions>
        <div class="hint" style="margin-top: 10px">
          这条能力会进体检派单：按「判定方式」分给对应探测器/任务/人工，证据要求即验收口径。
          扩展包（R9–R12）条目只在项目启用该包时参与派单。
        </div>
      </template>
    </el-drawer>
  </div>
</template>

<script setup>
import { computed, ref, watch } from 'vue'
import matrix from '@/data/role-matrix.json'

const m = matrix && typeof matrix === 'object' ? matrix : {}
const ALL = '全部'

// 包白名单（与 rolepacks / 构建脚本一致）；数据缺 pack 字段时一律降级为「核心」
const PACKS = [
  { key: '核心', type: 'primary' },
  { key: 'R9合规', type: 'danger' },
  { key: 'R10无障碍', type: 'success' },
  { key: 'R11平台生态', type: 'warning' },
  { key: 'R12独立QA', type: 'info' },
      { key: 'R13维护迁移', type: 'warning' },
]
const PACK_TYPES = Object.fromEntries(PACKS.map((p) => [p.key, p.type]))

function normPack(v) {
  if (v && typeof v === 'object') v = v.key ?? v.id ?? v.name ?? v.label ?? v.pack ?? ''
  const s = String(v ?? '').trim()
  if (!s) return '核心'
  const u = s.toUpperCase().replace(/[\s_\-—]+/g, '')
  if (u.includes('R10')) return 'R10无障碍'
  if (u.includes('R11')) return 'R11平台生态'
  if (u.includes('R13')) return 'R13维护迁移'
    if (u.includes('R12')) return 'R12独立QA'
  if (u.includes('R9')) return 'R9合规'
  return '核心'
}

function firstNum(...vals) {
  for (const v of vals) if (typeof v === 'number' && Number.isFinite(v)) return v
  return 0
}

const rawItems = computed(() => (Array.isArray(m.items) ? m.items.filter(Boolean) : []))
const items = computed(() => rawItems.value.map((it) => ({ ...it, pack: normPack(it.pack) })))

const roles = computed(() => {
  const list = Array.isArray(m.roles) ? m.roles.filter(Boolean).map(String) : []
  for (const it of items.value) if (it.role && !list.includes(it.role)) list.push(it.role)
  return list
})
const domains = computed(() => {
  const list = Array.isArray(m.domains) ? m.domains.filter(Boolean).map(String) : []
  for (const it of items.value) if (it.domain && !list.includes(it.domain)) list.push(it.domain)
  return list
})

const pack = ref(ALL)
const role = ref('')
const domain = ref('')
const level = ref('')
const kw = ref('')
const page = ref(1)
const size = 20
const drawer = ref(false)
const cur = ref(null)

const scopedItems = computed(() =>
  pack.value === ALL ? items.value : items.value.filter((it) => it.pack === pack.value),
)

const packCounts = computed(() => {
  const c = Object.fromEntries(PACKS.map((p) => [p.key, 0]))
  for (const it of items.value) c[it.pack] = (c[it.pack] || 0) + 1
  return c
})

const fullStats = computed(() => {
  const s = m.stats && typeof m.stats === 'object' ? m.stats : {}
  const lv = s.byLevel && typeof s.byLevel === 'object' ? s.byLevel : {}
  const list = items.value
  const naItems = list.filter((it) => it.level === '不适用').length
  const countLevel = (name) => list.filter((it) => it.level === name).length
  return {
    total: firstNum(s.total, list.length),
    defined: firstNum(s.defined, list.length - naItems),
    na: firstNum(s.na, lv['不适用'], naItems),
    p0: firstNum(lv.P0, countLevel('P0')),
    p1: firstNum(lv.P1, countLevel('P1')),
    holes: firstNum(s.holes, 0),
    byRole: s.byRole && typeof s.byRole === 'object' ? s.byRole : {},
  }
})

function normalizeStat(e) {
  if (typeof e === 'number' && Number.isFinite(e)) return { total: e, defined: null, na: null, p0: null }
  if (!e || typeof e !== 'object') return null
  const lv = e.byLevel && typeof e.byLevel === 'object' ? e.byLevel : {}
  const pick = (...vals) => {
    for (const v of vals) if (typeof v === 'number' && Number.isFinite(v)) return v
    return null
  }
  const total = pick(e.total, e.count, e.items, e.n)
  const defined = pick(e.defined, e.definedCount)
  const na = pick(e.na, e.naCount, lv['不适用'])
  const p0 = pick(e.p0, e.P0, lv.P0)
  if (total == null && defined == null && p0 == null) return null
  return { total, defined, na, p0 }
}

function packKeyMatch(k, key) {
  const norm = (x) => String(x ?? '').toUpperCase().replace(/[\s_\-—]+/g, '')
  const a = norm(k)
  const b = norm(key)
  if (!a || !b) return false
  return a === b || a.startsWith(b) || b.startsWith(a)
}

// 统计优先取数据自带的 packs（兼容 stats.byPack）；缺失时返回 null，由调用方回退全量
function packStatsOf(key) {
  if (!key || key === ALL) return null
  const srcs = [m.packs, m.stats && m.stats.byPack]
  for (const src of srcs) {
    if (!src || typeof src !== 'object') continue
    let hit = null
    for (const [k, v] of Object.entries(src)) {
      if (packKeyMatch(k, key)) {
        hit = v
        break
      }
    }
    if (hit == null) continue
    const st = normalizeStat(hit)
    if (st) return st
  }
  return null
}

const kpi = computed(() => {
  const full = fullStats.value
  if (pack.value === ALL) return { ...full, missing: false }
  const st = packStatsOf(pack.value)
  if (!st) return { ...full, missing: true }
  return {
    total: st.total ?? full.total,
    defined: st.defined,
    na: st.na,
    p0: st.p0,
    p1: null,
    holes: null,
    missing: false,
  }
})

const packSub = computed(() => {
  const rn = roles.value.length
  const dn = domains.value.length
  if (pack.value === ALL) {
    return `${rn} 个角色 × ${dn} 个能力域 = ${kpi.value.total} 条记录（定义 ${kpi.value.defined} 条 · 不适用 ${kpi.value.na} 条）；与项目无关，可直接套用`
  }
  if (kpi.value.missing) {
    return `${rn} 个角色 × ${dn} 个能力域 ·「${pack.value}」包统计字段暂缺，暂显示全量 ${kpi.value.total} 条；明细已按包筛选（${scopedItems.value.length} 条）`
  }
  return `${rn} 个角色 × ${dn} 个能力域 ·「${pack.value}」包 ${kpi.value.total} 条（定义 ${kpi.value.defined} 条 · P0 ${kpi.value.p0} 条）；扩展包按项目开关启用`
})

const scopeLabel = computed(() => (pack.value === ALL ? '全部包（核心 + R9–R12）' : pack.value))

const heatCols = computed(
  () => `120px repeat(${Math.max(1, domains.value.length)}, minmax(0, 1fr)) 60px`,
)

const cellMap = computed(() => {
  const map = new Map()
  for (const it of scopedItems.value) {
    if (!it.role || !it.domain) continue
    const k = `${it.role}\u0000${it.domain}`
    const cur = map.get(k) || { total: 0, defined: 0, na: 0 }
    cur.total += 1
    if (it.level === '不适用') cur.na += 1
    else cur.defined += 1
    map.set(k, cur)
  }
  return map
})

const EMPTY_CELL = { total: 0, defined: 0, na: 0 }

function cellStat(r, d) {
  return cellMap.value.get(`${r}\u0000${d}`) || EMPTY_CELL
}

function isNaOnly(r, d) {
  const s = cellStat(r, d)
  return s.total > 0 && s.defined === 0
}

function cellText(r, d) {
  if (isNaOnly(r, d)) return '—'
  const n = cellStat(r, d).defined
  return n || '·'
}

function cellTitle(r, d) {
  const s = cellStat(r, d)
  if (s.total > 0 && s.defined === 0) return `${r} × ${d}：不适用（已裁决并写明理由）· 包：${scopeLabel.value}`
  return `${r} × ${d}：${s.defined} 条能力 · 包：${scopeLabel.value}`
}

function cellClass(r, d) {
  const s = cellStat(r, d)
  if (s.total > 0 && s.defined === 0) return 'na'
  if (!s.defined) return 'empty'
  if (s.defined >= 2) return 'rich'
  return ''
}

function roleTotal(r) {
  if (pack.value === ALL) {
    const v = fullStats.value.byRole[r]
    if (typeof v === 'number' && Number.isFinite(v)) return v
  }
  let n = 0
  for (const it of scopedItems.value) if (it.role === r) n += 1
  return n
}

function packTagType(p) {
  return PACK_TYPES[p] || 'info'
}

function pick(r, d) {
  role.value = r
  domain.value = cellStat(r, d).total > 0 ? d : ''
  page.value = 1
}

const filtered = computed(() =>
  scopedItems.value.filter((it) => {
    if (role.value && it.role !== role.value) return false
    if (domain.value && it.domain !== domain.value) return false
    if (level.value && it.level !== level.value) return false
    if (kw.value && !(`${it.id}${it.name}${it.evidence}${it.note || ''}`).includes(kw.value)) return false
    return true
  }),
)
const pageCount = computed(() => Math.max(1, Math.ceil(filtered.value.length / size)))
const paged = computed(() => {
  const p = Math.min(page.value, pageCount.value)
  return filtered.value.slice((p - 1) * size, p * size)
})

const emptyText = computed(() => {
  if (pack.value !== ALL && !scopedItems.value.length) {
    return `「${pack.value}」包暂无条目（数据未提供 pack 字段时，条目一律归入「核心」）`
  }
  return '没有命中的条目'
})

watch([role, domain, level, kw, pack], () => (page.value = 1))

function open(row) {
  cur.value = row
  drawer.value = true
}
</script>

<style scoped>
.pack-row { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; margin: 4px 0 12px; }
.pack-row .pack-label { font-size: 12px; color: #6b7280; }
.pack-explain { line-height: 1.7; }
.heat { border: 1px solid var(--ah-border); border-radius: 10px; overflow: auto; }
.heat-head, .heat-row {
  display: grid;
  grid-template-columns: 120px repeat(8, minmax(0, 1fr)) 60px;
  align-items: center;
  min-width: 760px;
}
.heat-head { background: #f8fafc; font-size: 11.5px; color: #6b7280; }
.heat-head > span, .heat-row > span { padding: 7px 6px; text-align: center; }
.heat-corner { text-align: left !important; color: #9ca3af; }
.heat-col { text-align: center; }
.heat-row { border-top: 1px solid #f1f5f9; font-size: 12.5px; }
.heat-role { text-align: left !important; font-weight: 600; }
.heat-sum { color: #6b7280; }
.heat-cell {
  margin: 3px 4px; border-radius: 6px; cursor: pointer; font-weight: 600;
  background: #eef4ff; color: #1d4ed8;
}
.heat-cell:hover { outline: 2px solid #93c5fd; }
.heat-cell.rich { background: #dbeafe; }
.heat-cell.empty { background: #f3f4f6; color: #c0c8d4; font-weight: 400; }
.heat-cell.na { background: #fff7ed; color: #b45309; font-weight: 500; }
</style>
