<template>
  <div>

    <div class="card">
      <div class="card-h">
        <b>五形态交付物</b>
        <span class="sub">同一候选版本，附 SHA256SUMS。缺一即 GATE-04 不达标</span>
        <span class="right" style="display: inline-flex; align-items: center; gap: 12px">
          <span class="hint" style="display: inline-flex; align-items: center; gap: 6px; white-space: nowrap">
            <el-switch v-model="app.showCodes" size="small" />
            显示技术编码
          </span>
          <el-tooltip v-if="!canWrite" content="甲方只读" placement="bottom">
            <span style="display: inline-flex">
              <el-button size="small" disabled>重算 SHA</el-button>
            </span>
          </el-tooltip>
          <el-button v-else size="small" @click="recalc">重算 SHA</el-button>
        </span>
      </div>
      <div class="grid g5">
        <div v-for="f in forms" :key="f.key" class="card" style="padding: 14px">
          <div class="row">
            <el-icon :size="16"><component :is="f.icon" /></el-icon>
            <b style="font-size: 13px">{{ f.name }}</b>
            <span class="spacer"></span>
            <el-tag size="small" :type="f.ok ? 'success' : 'danger'" :effect="f.ok ? 'plain' : 'dark'">
              {{ f.ok ? '已出' : '缺' }}
            </el-tag>
          </div>
          <div class="hint" style="margin-top: 8px">{{ f.hint }}</div>
          <div class="mono muted" style="margin-top: 6px; font-size: 11px">{{ f.size }}</div>
        </div>
      </div>
    </div>

    <div class="card">
      <div class="card-h"><b>交付物清单</b><span class="sub">阶段 × 类型 × 接收人 × SHA</span></div>
      <el-table :data="paged" size="small">
        <el-table-column v-if="app.showCodes" prop="id" label="ID" width="70" />
        <el-table-column prop="name" label="交付物" min-width="220" />
        <el-table-column prop="stage" label="阶段" width="80" />
        <el-table-column prop="kind" label="形态" width="80" />
        <el-table-column label="路径/SHA256" min-width="180">
          <template #default="{ row }"><span :class="row.sha.startsWith('（') ? 'muted' : 'mono'">{{ row.sha }}</span></template>
        </el-table-column>
        <el-table-column prop="receiver" label="接收人" width="90" />
        <el-table-column label="状态" width="100">
          <template #default="{ row }">
            <el-tag size="small" :type="row.status === '已接收' ? 'success' : 'warning'" effect="plain">{{ row.status }}</el-tag>
          </template>
        </el-table-column>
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
      <div class="hint" style="margin-top: 8px">
        「已接收」必须同时有接收人与实际提交日期，否则 C-12 异常；缺 SHA 视为「未提交」，不是「待补」。
        <span v-if="lastRecalc">最近重算：{{ lastRecalc }}（演示环境未写入真实哈希）</span>
      </div>
    </div>

    <div class="card">
      <div class="card-h"><b>交付现场检查（审计 R3）</b><span class="sub">装不上 = 交付失败，排在功能之前</span></div>
      <el-table :data="onsite" size="small">
        <el-table-column prop="item" label="检查项" min-width="200" />
        <el-table-column prop="why" label="为什么" min-width="280" show-overflow-tooltip />
        <el-table-column label="状态" width="110">
          <template #default="{ row }">
            <el-tag size="small" :type="row.ok === 'ok' ? 'success' : row.ok === 'warn' ? 'warning' : 'danger'" effect="plain">
              {{ row.ok === 'ok' ? '已覆盖' : row.ok === 'warn' ? '部分' : '未覆盖' }}
            </el-tag>
          </template>
        </el-table-column>
      </el-table>
    </div>
  </div>
</template>

<script setup>
import { computed, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, logAudit, notify } from '@/stores/app'
import { deliverables } from '@/data/mock'

const rows = ref(deliverables.map((d) => ({ ...d })))
const lastRecalc = ref('')

const page = ref(1)
const pageSize = ref(20)

const total = computed(() => rows.value.length)
const pageCount = computed(() => Math.max(1, Math.ceil(total.value / pageSize.value)))
const paged = computed(() => rows.value.slice((page.value - 1) * pageSize.value, page.value * pageSize.value))

watch([pageSize], () => {
  page.value = 1
})

const forms = ref([
  { key: 'nsis', name: 'NSIS EXE', icon: 'Box', ok: true, hint: 'makensis 构建，支持服务注册', size: '（1.0.0）231 MB' },
  { key: 'msi', name: 'MSI', icon: 'Files', ok: true, hint: 'WiX 构建，perMachine + perUser', size: '（1.0.0）239.5 MB' },
  { key: 'portable', name: 'Portable EXE', icon: 'FolderOpened', ok: true, hint: '免安装，不可注册服务', size: '（1.0.0）212.9 MB' },
  { key: 'zip', name: 'ZIP', icon: 'Document', ok: false, hint: '便携压缩包（本版未做）', size: '—' },
  { key: 'docker', name: 'Docker tar', icon: 'Platform', ok: false, hint: 'docker save 产物（本版未构建）', size: '—' },
])

const onsite = [
  { item: '代码签名', why: '无签名 EXE 会被 SmartScreen / EDR 拦截，安装失败率极高', ok: 'warn' },
  { item: '无管理员权限安装', why: '客户普通账号装不了 perMachine，需要 perUser + Portable', ok: 'warn' },
  { item: '离线可用', why: '内网无外网，安装器不得联网下载依赖', ok: 'ok' },
  { item: '最低系统版本检测', why: 'Win10 21H2 以下启动即崩，需安装器前置校验', ok: 'no' },
  { item: '卸载残留检查', why: '数据目录/服务/注册表残留会导致重装失败', ok: 'warn' },
]

function nowStr() {
  const d = new Date()
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')} ${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`
}

async function recalc() {
  if (!canWrite.value) return
  try {
    await ElMessageBox.confirm(
      '将基于当前候选版本重算全部交付物的 SHA256，并覆盖现有 SHA256SUMS。重算结果会写入审计日志。',
      '重算 SHA',
      { confirmButtonText: '开始重算', cancelButtonText: '取消', type: 'warning' },
    )
  } catch {
    return // 取消：静默返回，不报错
  }

  const n = rows.value.length
  lastRecalc.value = nowStr()
  logAudit('重算 SHA', String(n), `重算 ${n} 个交付物的 SHA256（演示环境，哈希未变化）`)
  notify('交付物 SHA 已重算（演示）', 'success', `覆盖 ${n} 个交付物的 SHA256SUMS；演示环境未写入真实哈希`)
  ElMessage.success(`已重算 ${n} 个交付物的 SHA256（演示）`)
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
