<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>通用角色任务矩阵（R1–R12 · 5 个包）</b>
        <span class="sub">{{ statSub }}</span>
        <span class="right">
          <el-tag size="small" effect="plain">{{ scopeLabel }} {{ scopedTasks.length }} 条</el-tag>
          <el-tag size="small" type="danger" effect="plain">P0 {{ levelCounts.P0 }}</el-tag>
          <el-tag size="small" type="warning" effect="plain">P1 {{ levelCounts.P1 }}</el-tag>
          <el-tag size="small" type="info" effect="plain">P2 {{ levelCounts.P2 }}</el-tag>
        </span>
      </div>

      <div class="pack-row">
        <span class="pack-label">包</span>
        <el-radio-group v-model="pack" size="small">
          <el-radio-button :value="ALL">全部 {{ tasks.length }}</el-radio-button>
          <el-radio-button v-for="p in PACKS" :key="p.key" :value="p.key">
            {{ p.key }} {{ packCounts[p.key] }}
          </el-radio-button>
        </el-radio-group>
        <span class="hint">默认「全部」；扩展包按项目开关启用</span>
      </div>

      <el-alert
        type="info" :closable="false" show-icon style="margin-bottom: 12px"
        title="怎么用：派单时按角色把任务分下去，判据必须可截图/可断言；「关联能力」为空说明矩阵里还没有对应能力条目，应当回去补"
      >
        <span class="pack-explain">
          R9/R10/R11/R12 是扩展包，按项目开关启用；<b>没开不代表不重要，代表该项目不涉及</b>。
          只派发已启用包的任务；缺 <code>pack</code> 字段的任务一律按「核心」处理。
        </span>
      </el-alert>

      <div class="row" style="margin-bottom: 12px; flex-wrap: wrap">
        <el-select v-model="role" placeholder="角色" size="small" clearable style="width: 160px">
          <el-option v-for="r in roles" :key="r" :label="r" :value="r" />
        </el-select>
        <el-select v-model="level" placeholder="级别" size="small" clearable style="width: 100px">
          <el-option v-for="l in ['P0', 'P1', 'P2']" :key="l" :label="l" :value="l" />
        </el-select>
        <el-input v-model="kw" placeholder="搜任务 / 判据 / 证据" size="small" clearable style="width: 240px" />
        <span class="spacer"></span>
        <span class="hint">命中 {{ filtered.length }} 条</span>
      </div>

      <el-table :data="paged" size="small" :empty-text="emptyText" @row-click="open" style="cursor: pointer">
        <el-table-column prop="id" label="任务ID" width="100" class-name="mono muted" />
        <el-table-column prop="role" label="角色" width="120" />
        <el-table-column label="包" width="110">
          <template #default="{ row }">
            <el-tag size="small" :type="packTagType(row.pack)" effect="plain">{{ row.pack }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="name" label="任务" min-width="220" show-overflow-tooltip />
        <el-table-column prop="judge" label="判据（可断言）" min-width="320" show-overflow-tooltip />
        <el-table-column label="级别" width="76">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === 'P0' ? 'danger' : row.level === 'P1' ? 'warning' : 'info'" effect="plain">
              {{ row.level }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="关联能力" width="140">
          <template #default="{ row }">
            <span v-if="row.caps && row.caps.length" class="mono muted">{{ row.caps.join(', ') }}</span>
            <el-tag v-else size="small" type="warning" effect="plain">未关联</el-tag>
          </template>
        </el-table-column>
      </el-table>

      <div class="pager">
        <span class="hint">第 {{ page }} / {{ pageCount }} 页 · 共 {{ filtered.length }} 条</span>
        <el-pagination v-model:current-page="page" :page-size="size" :total="filtered.length"
          layout="prev, pager, next" small background />
      </div>
    </div>

    <div class="card">
      <div class="card-h"><b>覆盖缺口</b><span class="sub">诚实标注，不假装覆盖</span></div>
      <el-table :data="gaps" size="small">
        <el-table-column prop="k" label="项" width="220" />
        <el-table-column prop="v" label="现状" min-width="360" />
      </el-table>
    </div>

    <el-drawer v-model="drawer" :title="cur ? cur.id + ' · ' + cur.role : ''" size="560px">
      <template v-if="cur">
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="包">{{ cur.pack }}</el-descriptions-item>
          <el-descriptions-item label="任务">{{ cur.name }}</el-descriptions-item>
          <el-descriptions-item label="前置条件">{{ cur.pre || '—' }}</el-descriptions-item>
          <el-descriptions-item label="判据">{{ cur.judge }}</el-descriptions-item>
          <el-descriptions-item label="证据要求">{{ cur.evidence }}</el-descriptions-item>
          <el-descriptions-item label="级别">{{ cur.level }}</el-descriptions-item>
          <el-descriptions-item label="关联能力">{{ (cur.caps || []).join(', ') || '（未关联）' }}</el-descriptions-item>
        </el-descriptions>
        <div class="hint" style="margin-top: 10px">
          扩展包（R9–R12）任务只在项目启用该包时派单；未启用时不出现在派单清单里，但要在报告「未验证项」中列明。
        </div>
      </template>
    </el-drawer>
  </div>
</template>

<script setup>
import { computed, ref, watch } from 'vue'
import tasksJson from '@/data/role-tasks.json'

const t = tasksJson && typeof tasksJson === 'object' ? tasksJson : {}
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

const rawTasks = computed(() => (Array.isArray(t.tasks) ? t.tasks.filter(Boolean) : []))
const tasks = computed(() => rawTasks.value.map((x) => ({ ...x, pack: normPack(x.pack) })))

const roles = computed(() => {
  const list = Array.isArray(t.roles) ? t.roles.filter(Boolean).map(String) : []
  for (const x of tasks.value) if (x.role && !list.includes(x.role)) list.push(x.role)
  return list
})

const pack = ref(ALL)
const role = ref('')
const level = ref('')
const kw = ref('')
const page = ref(1)
const size = 20
const drawer = ref(false)
const cur = ref(null)

const scopedTasks = computed(() =>
  pack.value === ALL ? tasks.value : tasks.value.filter((x) => x.pack === pack.value),
)

const packCounts = computed(() => {
  const c = Object.fromEntries(PACKS.map((p) => [p.key, 0]))
  for (const x of tasks.value) c[x.pack] = (c[x.pack] || 0) + 1
  return c
})

const levelCounts = computed(() => {
  const c = { P0: 0, P1: 0, P2: 0 }
  for (const x of scopedTasks.value) if (c[x.level] != null) c[x.level] += 1
  return c
})

const perRole = computed(() => {
  const rn = roles.value.length
  if (!rn) return 0
  return Math.round(tasks.value.length / rn)
})

const scopeLabel = computed(() => (pack.value === ALL ? '全部包' : pack.value))

const statSub = computed(() => {
  if (pack.value === ALL) {
    return `每个角色约 ${perRole.value} 条标准任务，共 ${scopedTasks.value.length} 条；能力说"有没有"，任务说"能不能做成"`
  }
  return `「${pack.value}」包 ${scopedTasks.value.length} 条标准任务（P0 ${levelCounts.value.P0} / P1 ${levelCounts.value.P1} / P2 ${levelCounts.value.P2}）；未启用的包不参与派单`
})

const capRefCount = computed(() => {
  const s = t.stats && typeof t.stats === 'object' ? t.stats : {}
  if (typeof s.capRefs === 'number' && Number.isFinite(s.capRefs)) return s.capRefs
  const set = new Set()
  for (const x of tasks.value) for (const c of x.caps || []) set.add(c)
  return set.size
})

function packTagType(p) {
  return PACK_TYPES[p] || 'info'
}

const filtered = computed(() =>
  scopedTasks.value.filter((x) => {
    if (role.value && x.role !== role.value) return false
    if (level.value && x.level !== level.value) return false
    if (kw.value && !(`${x.id}${x.name}${x.judge}${x.evidence}`).includes(kw.value)) return false
    return true
  }),
)
const pageCount = computed(() => Math.max(1, Math.ceil(filtered.value.length / size)))
const paged = computed(() => {
  const p = Math.min(page.value, pageCount.value)
  return filtered.value.slice((p - 1) * size, p * size)
})

const emptyText = computed(() => {
  if (pack.value !== ALL && !scopedTasks.value.length) {
    return `「${pack.value}」包暂无任务（数据未提供 pack 字段时，任务一律归入「核心」）`
  }
  return '没有命中的任务'
})

watch([role, level, kw, pack], () => (page.value = 1))

const gaps = computed(() => [
  { k: '自动化', v: '0 条判据转成探测器/脚本，目前需人工按判据执行（建议先做 T-R2-04 / T-R6-01 / T-R7-02 / T-R8-04）' },
  { k: '能力覆盖', v: `${tasks.value.length} 条任务只引用 ${capRefCount.value} 条能力；能力矩阵中仍有若干定义无任务承接（如分享保存、事务重放、上传穿越）` },
  { k: '扩展包未启用', v: '扩展包未启用时，其任务不参与派单：没开不代表不重要，代表该项目不涉及；派单与报告须写明未启用的包及理由' },
  { k: '真实执行', v: '尚未在两个真实项目上逐条复跑；"曾漏掉"是文档映射，不是实测命中' },
  { k: '级别确认', v: 'P0 占比偏高，属"是否阻断签字"的自判，接入具体项目需按行业裁剪' },
])

function open(row) {
  cur.value = row
  drawer.value = true
}
</script>

<style scoped>
.pack-row { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; margin: 4px 0 12px; }
.pack-row .pack-label { font-size: 12px; color: #6b7280; }
.pack-explain { line-height: 1.7; }
</style>
