<template>
  <div>

    <div class="card">
      <div class="card-h">
        <b>能力矩阵</b>
        <span class="sub">标准条款 × 适用性 × 证据要求，在同一项目上的投影</span>
        <span class="right" style="display: inline-flex; align-items: center; gap: 12px">
          <el-radio-group v-model="gradeFilter" size="small">
            <el-radio-button value="">全部</el-radio-button>
            <el-radio-button value="L01">L0–L1 未覆盖</el-radio-button>
            <el-radio-button value="L34">L3–L4 已覆盖</el-radio-button>
          </el-radio-group>
          <span class="hint" style="display: inline-flex; align-items: center; gap: 6px; white-space: nowrap">
            <el-switch v-model="app.showCodes" size="small" />
            显示技术编码
          </span>
        </span>
      </div>

      <div class="row" style="margin-bottom: 12px; flex-wrap: wrap">
        <el-input v-model="kw" placeholder="搜索能力 / 条款 / 编号" size="small" clearable style="width: 240px" />
        <el-select v-model="domain" placeholder="功能域" size="small" clearable style="width: 130px">
          <el-option v-for="d in domains" :key="d" :label="d" :value="d" />
        </el-select>
        <el-select v-model="level" placeholder="级别" size="small" clearable style="width: 110px">
          <el-option v-for="l in ['P0', 'P1', 'P2']" :key="l" :label="l" :value="l" />
        </el-select>
        <el-select v-model="source" placeholder="来源" size="small" clearable style="width: 150px">
          <el-option v-for="s in sources" :key="s" :label="s" :value="s" />
        </el-select>
        <span class="spacer"></span>
        <div class="hint">
          覆盖 <b>{{ filtered.filter((c) => c.grade === 'L3' || c.grade === 'L4').length }}</b> /
          {{ filtered.length }} 条 · 门禁只认 L3 / L4
        </div>
      </div>

      <el-table :data="paged" size="small" @row-click="open" style="cursor: pointer">
        <el-table-column v-if="app.showCodes" prop="id" label="能力ID" width="130" />
        <el-table-column prop="name" label="能力条目" min-width="230" />
        <el-table-column prop="domain" label="域" width="80" />
        <el-table-column label="级别" width="70">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === 'P0' ? 'danger' : row.level === 'P1' ? 'warning' : 'info'" effect="plain">
              {{ row.level }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="source" label="来源" min-width="170" show-overflow-tooltip />
        <el-table-column prop="method" label="判定方式" width="90" />
        <el-table-column label="证据等级" width="90">
          <template #default="{ row }"><span class="lv" :class="'lv-' + row.grade">{{ row.grade }}</span></template>
        </el-table-column>
        <el-table-column v-if="app.showCodes" prop="evidence" label="证据" width="100">
          <template #default="{ row }">
            <span :class="row.evidence === '—' ? 'muted' : 'mono'">{{ row.evidence }}</span>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明" min-width="220" show-overflow-tooltip />
      </el-table>

      <div class="pager">
        <span class="hint">第 {{ page }} / {{ pageCount }} 页 · 共 {{ total }} 条</span>
        <el-pagination
          v-model:current-page="page"
          v-model:page-size="pageSize"
          :page-sizes="[10, 20, 50]"
          :total="total"
          layout="sizes, prev, pager, next, jumper"
          size="small"
          background
        />
      </div>
    </div>

    <div class="card">
      <div class="card-h"><b>证据等级说明</b><span class="sub">门禁只看 L3 / L4，L1「说了没做」不算覆盖</span></div>
      <el-table :data="levels" size="small" :show-header="true">
        <el-table-column label="等级" width="110">
          <template #default="{ row }"><span class="lv" :class="'lv-' + row.lv">{{ row.lv }}</span></template>
        </el-table-column>
        <el-table-column prop="name" label="含义" width="150" />
        <el-table-column prop="how" label="判定依据" min-width="320" />
        <el-table-column prop="count" label="当前数量" width="100" align="right" />
      </el-table>
    </div>

    <el-drawer v-model="drawer" :title="cur ? cur.name : ''" size="520px">
      <template v-if="cur">
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="能力ID">
            <span v-if="app.showCodes" class="mono">{{ cur.id }}</span>
            <span v-else class="muted">（技术编码已隐藏，可在表头开启）</span>
          </el-descriptions-item>
          <el-descriptions-item label="功能域">{{ cur.domain }}</el-descriptions-item>
          <el-descriptions-item label="级别">{{ cur.level }}</el-descriptions-item>
          <el-descriptions-item label="来源">{{ cur.source }}</el-descriptions-item>
          <el-descriptions-item label="判定方式">{{ cur.method }}</el-descriptions-item>
          <el-descriptions-item label="证据等级"><span class="lv" :class="'lv-' + cur.grade">{{ cur.grade }}</span></el-descriptions-item>
          <el-descriptions-item label="证据ID">
            <span v-if="app.showCodes" class="mono">{{ cur.evidence }}</span>
            <span v-else class="muted">（技术编码已隐藏，可在表头开启）</span>
          </el-descriptions-item>
          <el-descriptions-item label="说明">{{ cur.note || '—' }}</el-descriptions-item>
        </el-descriptions>

        <div class="sec-title">判定链</div>
        <el-steps direction="vertical" :active="stepOf(cur.grade)" style="height: 220px">
          <el-step title="L1 已声明" description="有条款 / 有文案 / 有接口" />
          <el-step title="L2 可实现" description="控件或接口存在，能调用（可能是空头）" />
          <el-step title="L3 已断言" description="自动化用例 + 证据哈希，可复核" />
          <el-step title="L4 已签字" description="人工确认，或豁免双签" />
        </el-steps>

        <div class="hint">
          缺口从这里产生：L0 未登记 → 直接阻断；L1/L2 停在「有但没验」，是「忘记密码」「消息中心」最容易藏身的地方。
        </div>
      </template>
    </el-drawer>
  </div>
</template>

<script setup>
import { computed, ref, watch } from 'vue'
import { app, isClient } from '@/stores/app'
import { capabilities } from '@/data/mock'

const kw = ref('')
const domain = ref('')
const level = ref('')
const source = ref('')
const gradeFilter = ref('')
const drawer = ref(false)
const cur = ref(null)

const page = ref(1)
const pageSize = ref(20)

const domains = [...new Set(capabilities.map((c) => c.domain))]
const sources = [...new Set(capabilities.map((c) => c.source.split(' ')[0]))]

const filtered = computed(() =>
  capabilities.filter((c) => {
    if (kw.value && !(c.name + c.id + c.source).includes(kw.value)) return false
    if (domain.value && c.domain !== domain.value) return false
    if (level.value && c.level !== level.value) return false
    if (source.value && !c.source.startsWith(source.value)) return false
    if (gradeFilter.value === 'L01' && !['L0', 'L1'].includes(c.grade)) return false
    if (gradeFilter.value === 'L34' && !['L3', 'L4'].includes(c.grade)) return false
    return true
  }),
)

const total = computed(() => filtered.value.length)
const pageCount = computed(() => Math.max(1, Math.ceil(total.value / pageSize.value)))
const paged = computed(() => filtered.value.slice((page.value - 1) * pageSize.value, page.value * pageSize.value))

// 任一筛选条件或每页条数变化 → 回到第 1 页
watch([kw, domain, level, source, gradeFilter, pageSize], () => {
  page.value = 1
})

const levels = computed(() => {
  const m = { L0: 0, L1: 0, L2: 0, L3: 0, L4: 0 }
  capabilities.forEach((c) => (m[c.grade] += 1))
  return [
    { lv: 'L0', name: '未登记', how: '连条目都没有 → 门禁阻断', count: m.L0 },
    { lv: 'L1', name: '已声明', how: '只有文案/接口/注释，不算覆盖', count: m.L1 },
    { lv: 'L2', name: '可实现', how: '控件或接口在，能调用（可能是空头）', count: m.L2 },
    { lv: 'L3', name: '已断言', how: '自动化用例 + 证据哈希，可复核', count: m.L3 },
    { lv: 'L4', name: '已签字', how: '人工确认通过，或豁免双签', count: m.L4 },
  ]
})

function open(row) {
  cur.value = row
  drawer.value = true
}

function stepOf(g) {
  return { L0: 0, L1: 1, L2: 2, L3: 3, L4: 4 }[g] ?? 0
}
</script>

<style scoped>
.pager {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 12px;
  flex-wrap: wrap;
  margin-top: 12px;
}
</style>
