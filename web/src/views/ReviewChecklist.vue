<script setup>
/**
 * 评审清单：八维度 × 视角 × 生命周期。
 * 数据来自 web/src/data/review-checklist.json（由 scripts/build-review-checklist.py 编译，唯一真源是 docs/评审清单_V1.0.csv）。
 * 用法：先选维度看「每个维度该问什么」，再按视角/阶段筛，最后逐条对判据与证据。
 */
import { computed, ref } from 'vue'
import raw from '@/data/review-checklist.json'
import EmptyState from '@/components/EmptyState.vue'

const DIM_DESC = {
  人: '谁在什么权限下用它：正常是谁、异常时谁被影响',
  时间: '生命周期每个阶段失败会怎样：升级/降级/卸载/断电',
  数据: '异常数据与边界：长路径、中文、符号链接、路径穿越',
  环境: '换机器/换系统/换网络还成立吗：OS、区域、DPI、断网、EDR',
  攻击: '谁能让它做不该做的事：STRIDE 六类 + 信任边界',
  代码: '并发/异常/资源/版本是否可靠：压测、注入、BUILD_ID',
  运维: '出问题能不能发现、能不能恢复：健康检查、备份、回滚',
  商业: '承诺、合规、责任、退出成本是否清楚',
}

const items = ref(raw.items || [])
const dims = ref(raw.dimensions || [])
const dim = ref('')
const role = ref('')
const stage = ref('')
const level = ref('')
const kw = ref('')

const roles = computed(() => [...new Set(items.value.map((i) => i.role))])
const stages = computed(() => [...new Set(items.value.map((i) => i.stage))])

const rows = computed(() =>
  items.value.filter((i) => {
    if (dim.value && i.dimension !== dim.value) return false
    if (role.value && i.role !== role.value) return false
    if (stage.value && i.stage !== stage.value) return false
    if (level.value && i.level !== level.value) return false
    if (kw.value) {
      const t = kw.value.trim().toLowerCase()
      if (![i.question, i.judge, i.evidence, i.role, i.dimension].join(' ').toLowerCase().includes(t)) return false
    }
    return true
  }),
)

const stats = computed(() => {
  const byDim = {}
  for (const d of dims.value) byDim[d] = items.value.filter((i) => i.dimension === d).length
  return { total: items.value.length, p0: items.value.filter((i) => i.level === 'P0').length, byDim }
})

const dimDesc = computed(() => DIM_DESC[dim.value] || '')
</script>

<template>
  <div class="page">
    <div class="card head">
      <div class="title-row">
        <b>评审清单（八维度 × 视角 × 生命周期）</b>
        <el-tag size="small" type="info">{{ stats.total }} 条</el-tag>
        <el-tag size="small" type="danger">P0 {{ stats.p0 }}</el-tag>
      </div>
      <div class="hint">
        每个维度固定问三句话：<b>正常情况是什么、异常情况是什么、谁会被影响</b>。
        没有判据的检查项等于没检查；没有证据的「通过」不算通过。
      </div>
      <div class="dim-grid">
        <div
          v-for="d in dims"
          :key="d"
          class="dim-chip"
          :class="{ on: dim === d }"
          @click="dim = dim === d ? '' : d"
        >
          <span class="dim-name">{{ d }}</span>
          <span class="dim-num">{{ stats.byDim[d] }}</span>
        </div>
      </div>
      <div v-if="dimDesc" class="dim-desc">{{ dim }}：{{ dimDesc }}</div>
    </div>

    <div class="card">
      <div class="filters">
        <el-select v-model="role" placeholder="视角" clearable size="small" style="width: 140px">
          <el-option v-for="r in roles" :key="r" :label="r" :value="r" />
        </el-select>
        <el-select v-model="stage" placeholder="阶段" clearable size="small" style="width: 140px">
          <el-option v-for="s in stages" :key="s" :label="s" :value="s" />
        </el-select>
        <el-select v-model="level" placeholder="级别" clearable size="small" style="width: 100px">
          <el-option label="P0" value="P0" />
          <el-option label="P1" value="P1" />
        </el-select>
        <el-input v-model="kw" placeholder="搜问题 / 判据 / 证据" clearable size="small" style="width: 240px" />
        <span class="count">命中 {{ rows.length }} 条</span>
      </div>

      <EmptyState v-if="!rows.length" text="没有匹配的检查项，放宽筛选试试" />
      <el-table v-else :data="rows" size="small" border max-height="560">
        <el-table-column prop="id" label="ID" width="86" />
        <el-table-column prop="dimension" label="维度" width="70" />
        <el-table-column prop="role" label="视角" width="110" />
        <el-table-column prop="stage" label="阶段" width="90" />
        <el-table-column prop="question" label="问题" min-width="220" show-overflow-tooltip />
        <el-table-column label="正常 / 异常" min-width="260">
          <template #default="{ row }">
            <div class="ok-line">正常：{{ row.normal }}</div>
            <div class="bad-line">异常：{{ row.abnormal }}</div>
          </template>
        </el-table-column>
        <el-table-column prop="affected" label="谁受影响" width="120" show-overflow-tooltip />
        <el-table-column prop="judge" label="判据" min-width="200" show-overflow-tooltip />
        <el-table-column prop="evidence" label="证据要求" min-width="180" show-overflow-tooltip />
        <el-table-column label="级别" width="70">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === 'P0' ? 'danger' : 'warning'">{{ row.level }}</el-tag>
          </template>
        </el-table-column>
      </el-table>
    </div>
  </div>
</template>

<style scoped>
.page { padding: 12px; display: flex; flex-direction: column; gap: 12px; }
.card {
  background: var(--ah-card, #fff);
  border: 1px solid var(--ah-border, #e6e8ef);
  border-radius: 10px;
  padding: 14px 16px;
}
.title-row { display: flex; align-items: center; gap: 10px; font-size: 16px; }
.hint { margin-top: 8px; font-size: 12.5px; color: var(--ah-muted, #64748b); line-height: 1.7; }
.dim-grid { display: flex; flex-wrap: wrap; gap: 8px; margin-top: 12px; }
.dim-chip {
  display: inline-flex; align-items: center; gap: 6px;
  padding: 5px 12px; border-radius: 999px; cursor: pointer;
  border: 1px solid var(--ah-border, #e6e8ef); font-size: 13px;
  background: #f8fafc; user-select: none;
}
.dim-chip.on { background: #2563eb; color: #fff; border-color: #2563eb; }
.dim-num { opacity: 0.75; font-size: 12px; }
.dim-desc { margin-top: 10px; font-size: 12.5px; color: #334155; }
.filters { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; margin-bottom: 10px; }
.count { margin-left: auto; font-size: 12.5px; color: var(--ah-muted, #64748b); }
.ok-line { color: #0f766e; font-size: 12.5px; }
.bad-line { color: #b91c1c; font-size: 12.5px; }
@media (max-width: 720px) {
  .filters :deep(.el-select), .filters :deep(.el-input) { width: 100% !important; }
  .count { margin-left: 0; }
}
</style>
