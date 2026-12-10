<template>
  <div>

    <div class="card">
      <div class="card-h">
        <b>豁免管理</b>
        <span class="sub">三要素：理由 · 双签 · 期限 + 复审日。缺一不成立</span>
        <span class="right" style="display: inline-flex; align-items: center; gap: 12px">
          <span class="hint" style="display: inline-flex; align-items: center; gap: 6px; white-space: nowrap">
            <el-switch v-model="app.showCodes" size="small" />
            显示技术编码
          </span>
          <el-button v-if="canWrite" type="primary" size="small" @click="dlg = true">
            <el-icon><Plus /></el-icon>申请豁免
          </el-button>
          <el-tooltip v-else content="甲方只读" placement="bottom">
            <span style="display: inline-flex">
              <el-button type="primary" size="small" disabled>
                <el-icon><Plus /></el-icon>申请豁免
              </el-button>
            </span>
          </el-tooltip>
        </span>
      </div>

      <el-alert
        type="warning" :closable="false" show-icon
        title="到期未复审 → 自动回到 P0 → 阻断签字。豁免不是「永久删除」，是「带期限的挂账」。"
        style="margin-bottom: 12px"
      />

      <el-table :data="paged" size="small">
        <el-table-column v-if="app.showCodes" prop="id" label="豁免ID" width="100" />
        <el-table-column v-if="app.showCodes" prop="finding" label="关联缺口" width="100" />
        <el-table-column prop="reason" label="理由" min-width="300" show-overflow-tooltip />
        <el-table-column prop="risk" label="风险" width="140" show-overflow-tooltip />
        <el-table-column prop="approvedBy" label="审批" width="170" show-overflow-tooltip />
        <el-table-column prop="due" label="复审日" width="110" />
        <el-table-column label="剩余" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.daysLeft <= 30 ? 'danger' : 'info'" effect="plain">{{ row.daysLeft }} 天</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="100">
          <template #default="{ row }">
            <el-tag size="small" :type="row.status === '生效' ? 'success' : 'warning'" effect="plain">{{ row.status }}</el-tag>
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
    </div>

    <div class="grid g2" style="margin-top: 12px">
      <div class="card">
        <div class="card-h"><b>单人模式下的双签</b></div>
        <el-table :data="modes" size="small">
          <el-table-column prop="k" label="环节" width="130" />
          <el-table-column prop="v" label="单人模式做法" min-width="260" />
        </el-table>
        <div class="hint" style="margin-top: 8px">
          底线：报告首页必须显示「单人模式，豁免未经第二人确认」——让签字的人知道自己在承担什么。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>连续豁免升级</b></div>
        <div class="hint" style="line-height: 2">
          同一能力连续 2 次豁免 → 强制升级为「范围外变更单」，由更高一级审批；<br />
          连续 3 次 → 系统在报告中标记「长期挂账」，不得作为放行依据。
        </div>
        <el-alert type="info" :closable="false" style="margin-top: 10px"
          title="目的：防「年年豁免、永远不做」。" />
      </div>
    </div>

    <el-dialog v-model="dlg" title="申请豁免" width="560px">
      <el-form label-width="90px" size="default">
        <el-form-item label="关联缺口">
          <el-input v-model="form.finding" placeholder="F-0004" />
        </el-form-item>
        <el-form-item label="理由">
          <el-input v-model="form.reason" type="textarea" :rows="2" placeholder="技术不可行 / 范围外 / 客户同意（需附依据）" />
        </el-form-item>
        <el-form-item label="风险">
          <el-input v-model="form.risk" placeholder="不做的后果，以及谁承担" />
        </el-form-item>
        <el-form-item label="复审日">
          <el-date-picker v-model="form.due" type="date" value-format="YYYY-MM-DD" placeholder="默认 30 天后" style="width: 100%" />
        </el-form-item>
      </el-form>
      <div class="hint">提交时须二次填写豁免理由（≥ 6 字）；提交后进入延迟复核：24h 无异议自动生效。</div>
      <template #footer>
        <el-button size="small" @click="dlg = false">取消</el-button>
        <el-button type="primary" size="small" @click="submitWaiver">提交申请</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, logAudit, notify } from '@/stores/app'
import { waivers } from '@/data/mock'

const dlg = ref(false)
const rows = ref(waivers.map((w) => ({ ...w })))
const form = reactive({ finding: '', reason: '', risk: '', due: '' })

const page = ref(1)
const pageSize = ref(20)

const total = computed(() => rows.value.length)
const pageCount = computed(() => Math.max(1, Math.ceil(total.value / pageSize.value)))
const paged = computed(() => rows.value.slice((page.value - 1) * pageSize.value, page.value * pageSize.value))

watch([pageSize], () => {
  page.value = 1
})

const modes = [
  { k: '豁免审批', v: '延迟复核 24h 自动生效，必须先写理由' },
  { k: '裁剪「不适用」', v: '同上；报告标注「未经第二人确认」' },
  { k: '签字', v: '单人签字有效，但快照标注 mode=单人模式' },
  { k: '外部复核人', v: '可选：只读 + 驳回权，不占席位' },
]

function nextWaiverId() {
  const max = rows.value.reduce((m, w) => Math.max(m, Number(String(w.id).replace(/\D/g, '')) || 0), 0)
  return 'W-' + String(max + 1).padStart(4, '0')
}

function dueInDays(days) {
  const d = new Date()
  d.setDate(d.getDate() + days)
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`
}

function daysLeftOf(due) {
  const end = new Date(String(due) + 'T23:59:59')
  if (Number.isNaN(end.getTime())) return 30
  return Math.max(0, Math.ceil((end.getTime() - Date.now()) / 86400000))
}

async function submitWaiver() {
  if (!canWrite.value) return
  let reason
  try {
    const { value } = await ElMessageBox.prompt(
      '豁免理由为必填项（至少 6 个字），提交后会同步写入审计日志。',
      '填写豁免理由',
      {
        confirmButtonText: '提交豁免',
        cancelButtonText: '取消',
        inputType: 'textarea',
        inputPlaceholder: '技术不可行 / 范围外 / 客户同意（需附依据）',
        inputValue: form.reason || '',
        inputValidator: (v) => (String(v || '').trim().length >= 6 ? true : '豁免理由至少 6 个字'),
      },
    )
    reason = String(value).trim()
  } catch {
    return // 取消：静默返回，不报错
  }

  const id = nextWaiverId()
  const due = form.due || dueInDays(30)
  rows.value.unshift({
    id,
    finding: (form.finding || '').trim() || '—',
    reason,
    risk: (form.risk || '').trim() || '待评估',
    requestedBy: '我',
    approvedBy: '（单人模式：待外部复核）',
    due,
    status: '待复核',
    daysLeft: daysLeftOf(due),
  })
  form.finding = form.reason = form.risk = form.due = ''
  dlg.value = false
  page.value = 1

  notify('豁免已提交（演示）', 'warning', reason)
  logAudit('申请豁免', id, reason)
  ElMessage.success('豁免已提交（演示，进入 24h 延迟复核）')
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
