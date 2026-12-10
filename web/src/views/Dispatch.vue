<template>
  <div>

    <div class="card">
      <div class="card-h">
        <b>派单与覆盖清单</b>
        <span class="sub">检查范围由<b>系统生成</b>，AI 不能自选——这是防“只查自己会的”的唯一办法</span>
        <span class="right">
          <el-tag size="small" type="info" effect="plain">候选 {{ candidate }}</el-tag>
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="bottom">
            <span style="margin-left: 8px">
              <el-button size="small" :disabled="!canWrite" @click="assignAll">
                <el-icon><Promotion /></el-icon>一键派单（剩余 {{ kpi.total - kpi.assigned }}）
              </el-button>
            </span>
          </el-tooltip>
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="bottom">
            <span class="dispatch-actions" style="margin-left: 8px">
              <el-button size="small" type="primary" plain :disabled="!canWrite" @click="batchReceipt">
                <el-icon><Tickets /></el-icon>批量回执
              </el-button>
              <el-button size="small" :disabled="!canWrite" @click="selectFiltered">全选筛选结果</el-button>
              <el-button size="small" :disabled="!canWrite" @click="importDlg = true">导入技术检查结果</el-button>
              <el-button size="small" :disabled="!canWrite || !selected.length" @click="clearSel">
                清空选择（{{ selected.length }}）
              </el-button>
            </span>
          </el-tooltip>
        </span>
      </div>

      <div class="grid g4" style="margin-bottom: 12px">
        <div class="kpi"><div class="k">已派</div><div class="v">{{ kpi.assigned }}<small>/{{ kpi.total }}</small></div></div>
        <div class="kpi ok"><div class="k">已回填</div><div class="v">{{ kpi.filled }}</div><div class="f">回填率 {{ Math.round((kpi.filled / kpi.total) * 100) }}%</div></div>
        <div class="kpi warn"><div class="k">拒收</div><div class="v">{{ kpi.rejected }}</div><div class="f">422：证据不合规</div></div>
        <div class="kpi bad"><div class="k">未回填</div><div class="v">{{ kpi.unfilled }}</div><div class="f">未回填即视为未检查</div></div>
      </div>

      <el-progress
        :percentage="Math.round((kpi.filled / kpi.total) * 100)"
        :stroke-width="10" :color="'#2563eb'"
        style="margin-bottom: 14px"
      />

      <!-- 覆盖完整性：回填数少于派单数 → 报告不受理（不是扣分） -->
      <div class="cov-card" :class="coverageComplete ? 'ok' : 'bad'">
        <div class="cov-head">
          <span class="t">覆盖完整性</span>
          <span class="s">覆盖清单少于派单数 → 报告不受理</span>
          <span class="spacer"></span>
          <el-tag v-if="isClient" size="small" type="info" effect="plain">甲方只读</el-tag>
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="bottom">
            <span>
              <el-button size="small" type="primary" plain :disabled="!canWrite" @click="missingOpen = true">
                <el-icon><View /></el-icon>查看未回填项（{{ missingRows.length }}）
              </el-button>
            </span>
          </el-tooltip>
        </div>

        <div class="cov-verdict" :class="coverageComplete ? 'ok' : 'bad'">
          <el-icon :size="19"><CircleCheck v-if="coverageComplete" /><Warning v-else /></el-icon>
          <span>{{ coverageText }}</span>
        </div>

        <div v-if="!coverageComplete" class="cov-note">
          未回填 = 未检查，不得计入通过。缺项包含「未派 / 未回填 / 拒收」，必须补齐回填或重新提交后，报告才可受理。
        </div>
        <div v-else class="cov-note ok">
          全部检查项均已回填，覆盖清单完整，报告可受理。
        </div>

        <div class="grid g3 cov-metrics">
          <div class="cov-m">
            <span class="k">已回填</span>
            <span class="v ok">{{ kpi.filled }}<small>/{{ kpi.total }}</small></span>
          </div>
          <div class="cov-m">
            <span class="k">拒收</span>
            <span class="v bad">{{ kpi.rejected }}</span>
          </div>
          <div class="cov-m">
            <span class="k">未派 + 未回填</span>
            <span class="v warn">{{ kpi.unfilled }}</span>
          </div>
        </div>
      </div>

      <div class="row" style="margin-bottom: 10px; flex-wrap: wrap">
        <el-select v-model="st" placeholder="状态" size="small" clearable :disabled="!canWrite" style="width: 130px">
          <el-option v-for="s in ['未派', '已回填', '未回填', '拒收']" :key="s" :label="s" :value="s" />
        </el-select>
        <el-select v-model="who" placeholder="派给" size="small" clearable :disabled="!canWrite" style="width: 150px">
          <el-option v-for="w in assignees" :key="w" :label="w" :value="w" />
        </el-select>
        <el-tooltip :disabled="canWrite" content="甲方只读" placement="bottom">
          <span>
            <el-select
              v-model="viewFilter"
              placeholder="按视角筛选"
              size="small"
              clearable
              :disabled="!canWrite"
              style="width: 170px"
              title="只列出本项目已启用包的视角"
            >
              <el-option v-for="v in viewOptions" :key="v.key" :label="`${v.name}（${v.pack}）`" :value="v.key" />
            </el-select>
          </span>
        </el-tooltip>
        <span v-if="viewFilter" class="hint">
          仅显示需要「{{ viewName(viewFilter) }}」视角的 {{ filtered.length }} 项
        </span>
        <span class="spacer"></span>
        <span class="hint">被拒收的项不会自动消失，必须重新提交</span>
      </div>

      <div class="row code-bar">
        <span class="hint">
          {{ app.showCodes ? '技术编码已显示（DSP-001 / BSL-021 等内部编号）' : '技术编码已隐藏，可在右上角开启' }}
        </span>
        <span class="spacer"></span>
        <span class="hint">显示技术编码</span>
        <el-switch v-model="app.showCodes" size="small" />
      </div>

      <div class="card" style="margin: 12px 0; padding: 12px">
        <div class="card-h" style="margin-bottom: 8px; flex-wrap: wrap">
          <b>视角覆盖（{{ viewCoverage.length }} 视角）</b>
          <el-tag class="pack-on" size="small" type="primary" effect="plain">
            本项目已启用：{{ enabledLabel }}
          </el-tag>
          <span class="sub">
            按检查项类型自动分配视角，只派已启用包的视角；反对者/验收方为全局必选项。当前 {{ load.viewTasks }} 条单项视角任务 + {{ load.globalTasks }} 条全局任务 = {{ load.total }} 条
          </span>
        </div>
        <div class="view-grid">
          <div
            v-for="v in coverage"
            :key="v.key"
            class="view-cell"
            :class="{ done: v.applicable > 0 && v.rate === 100, none: v.applicable === 0 }"
            :title="`${v.name} · 所属包：${v.pack}`"
          >
            <div class="view-name">
              {{ v.name }}
              <span v-if="v.pack !== CORE_PACK" class="view-pack">{{ v.pack }}</span>
              <span class="muted" style="font-size: 11px"> · {{ v.done }}/{{ v.applicable }}</span>
            </div>
            <el-progress :percentage="v.applicable ? v.rate : 100" :stroke-width="5" :show-text="false"
              :color="v.applicable === 0 ? '#d1d5db' : v.rate === 100 ? '#16a34a' : '#d97706'" />
            <div class="view-desc">{{ v.desc }}</div>
          </div>
        </div>
        <div v-if="disabledPacks.length" class="view-off">
          未启用：{{ disabledPacks.join('、') }}（该项目不涉及，可在项目里打开）
        </div>
        <div v-else class="view-off all">未启用：无 —— 全部 {{ enabledPacksCount }} 个包已启用，{{ viewCoverage.length }} 个视角全部参与派单</div>
        <div class="row" style="margin-top: 8px; flex-wrap: wrap; gap: 6px">
          <el-tag v-for="g in GLOBAL_VIEW_TASKS" :key="g.key" size="small" :type="g.blocking ? 'danger' : 'info'" effect="plain">
            {{ g.title }}{{ g.blocking ? '（阻断）' : '' }}
          </el-tag>
        </div>
      </div>

      <el-table v-if="!narrow" v-loading="loading" :data="paged" size="small" @selection-change="onSelect" row-key="id">
          <el-table-column type="selection" width="42" />
        <el-table-column v-if="app.showCodes" prop="id" label="派单ID" width="96" class-name="mono muted" />
        <el-table-column prop="check" label="检查项" min-width="290" show-overflow-tooltip :formatter="checkFormatter" />
        <el-table-column prop="method" label="判定方式" width="90" />
        <el-table-column prop="to" label="派给" width="120" />
        <el-table-column label="需视角" width="190">
          <template #default="{ row }">
            <el-tag
              v-for="v in viewsForRow(row)"
              :key="v"
              size="small"
              effect="plain"
              style="margin-right: 4px"
              :title="viewTitle(v)"
            >
              {{ viewName(v) }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="96">
          <template #default="{ row }">
            <el-tag size="small" :type="statusType(row.status)" :effect="row.status === '拒收' ? 'dark' : 'plain'">
              {{ row.status }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="判定" width="100">
          <template #default="{ row }">
            <span :class="row.verdict === '不通过' ? 'sev-text bad' : row.verdict === '通过' ? 'sev-text ok' : 'muted'">
              {{ row.verdict }}
            </span>
          </template>
        </el-table-column>
        <el-table-column label="证据" width="100">
          <template #default="{ row }">
            <span v-if="!row.evidence" class="muted">缺失</span>
            <span v-else-if="app.showCodes" class="mono">{{ row.evidence }}</span>
            <el-tag v-else size="small" type="info" effect="plain">已存证</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="at" label="时间" width="140" />
        <el-table-column label="操作" width="90">
          <template #default="{ row }">
            <el-button v-if="canWrite && row.status === '拒收'" size="small" text type="primary" @click.stop="openResubmit(row)">重交</el-button>
            <span v-else class="muted" style="font-size: 12px">—</span>
          </template>
        </el-table-column>
        <template #empty>
          <EmptyState title="没有符合条件的派单" desc="清空筛选，或对新候选发起派单" />
        </template>
      </el-table>

      <!-- 窄屏：一条派单一张卡，不做横向滑动表格 -->
      <div v-else v-loading="loading" class="dispatch-cards">
        <template v-if="paged.length">
          <article
            v-for="row in paged"
            :key="row.id"
            class="d-card"
            :class="{ 'is-selected': isSelected(row) }"
          >
            <el-checkbox
              class="card-check"
              :model-value="isSelected(row)"
              :aria-label="`选择检查项 ${checkFormatter(row)}`"
              @change="toggleRow(row)"
            />
            <div class="d-body">
              <div class="d-top">
                <span class="d-check">{{ checkFormatter(row) }}</span>
                <el-tag
                  class="d-status"
                  size="small"
                  :type="statusType(row.status)"
                  :effect="row.status === '拒收' ? 'dark' : 'plain'"
                >
                  {{ row.status }}
                </el-tag>
              </div>
              <div class="d-meta">
                <span class="d-meta-item"><span class="d-k">派给</span>{{ row.to }}</span>
                <span class="d-dot">·</span>
                <span class="d-meta-item"><span class="d-k">判定方式</span>{{ row.method }}</span>
                <span class="d-dot">·</span>
                <span class="d-meta-item">
                  <span class="d-k">判定结果</span>
                  <span :class="verdictClass(row)">{{ row.verdict }}</span>
                </span>
              </div>
              <div class="d-foot">
                <span class="d-meta-item">
                  <span class="d-k">证据</span>
                  <el-tag v-if="row.evidence" size="small" type="info" effect="plain">已存证</el-tag>
                  <span v-else class="muted">缺失</span>
                </span>
                <span class="d-time"><span class="d-k">时间</span>{{ row.at }}</span>
              </div>
            </div>
              <div class="d-actions" v-if="canWrite && row.status === '拒收'">
                <el-button size="small" text type="primary" @click.stop="openResubmit(row)">重交证据</el-button>
              </div>
          </article>
        </template>
        <EmptyState v-else title="没有符合条件的派单" desc="清空筛选，或对新候选发起派单" />
      </div>

      <div class="pager-wrap">
        <el-pagination
          v-model:current-page="page"
          v-model:page-size="size"
          :page-sizes="[10, 20, 50]"
          :total="filtered.length"
          layout="sizes, prev, pager, next, total"
          background
          size="small"
        />
        <div class="pager-text">第 {{ page }} / {{ pageCount }} 页 · 共 {{ filtered.length }} 条</div>
      </div>
    </div>

    <div class="grid g2 bottom-grid" style="margin-top: 12px">
      <div class="card">
        <div class="card-h"><b>未验证项（必须显式列出）</b><span class="sub">不许沉默</span></div>
        <el-table :data="unverified" size="small">
          <el-table-column prop="item" label="未验证内容" min-width="200" />
          <el-table-column prop="reason" label="原因" min-width="200" show-overflow-tooltip />
          <el-table-column prop="plan" label="计划" width="120" />
        </el-table>
        <div class="hint" style="margin-top: 8px">
          报告首屏会固定显示未验证项数量——**“没查”和“查了没问题”必须能被区分**。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>派单规则</b></div>
        <div class="hint" style="line-height: 2.1">
          ① 范围由系统按「适用条款 × 项目画像」生成，AI 不能增加或跳过；<br />
          ② 覆盖清单少于派单数 → 报告<b>不受理</b>（不是扣分）；<br />
          ③ 拒收（422）必须给出可执行修正建议，重复提交用幂等键；<br />
          ④ 未回填项在报告中单列，<b>不计入通过</b>；<br />
          ⑤ 同一检查项在同一候选上重跑，更新证据而不新建缺口。
        </div>
      </div>
    </div>

    <el-drawer v-model="missingOpen" title="未回填项 · 报告不受理原因" size="760px">
      <div class="hint" style="margin-bottom: 10px">
        共 <b>{{ missingRows.length }}</b> 项缺覆盖：未派 / 未回填 / 拒收都算缺项，必须在报告首屏单列，
        <b>不计入通过</b>。
      </div>
      <el-table :data="missingRows" size="small">
        <el-table-column label="检查项" min-width="200" show-overflow-tooltip>
          <template #default="{ row }">
            <span :class="app.showCodes ? 'mono' : ''">{{ checkFormatter(row) }}</span>
          </template>
        </el-table-column>
        <el-table-column prop="to" label="派给" width="104" show-overflow-tooltip />
        <el-table-column label="状态" width="80">
          <template #default="{ row }">
            <el-tag size="small" :type="statusType(row.status)" :effect="row.status === '拒收' ? 'dark' : 'plain'">
              {{ row.status }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="原因 / 拒收原因" min-width="246" show-overflow-tooltip>
          <template #default="{ row }">{{ missReason(row) }}</template>
        </el-table-column>
        <el-table-column label="操作" width="90">
          <template #default="{ row }">
            <el-tooltip :disabled="canWrite" content="甲方只读" placement="top">
              <span>
                <el-button size="small" text type="primary" :disabled="!canWrite" @click="goHandle(row)">
                  去处理
                </el-button>
              </span>
            </el-tooltip>
          </template>
        </el-table-column>
        <template #empty>
          <EmptyState title="没有未回填项" desc="覆盖清单已全部回填，报告可受理" />
        </template>
      </el-table>
    </el-drawer>

    <el-dialog v-model="resubmitDlg" title="重新提交证据" width="520px">
      <el-alert type="info" :closable="false" show-icon style="margin-bottom: 12px"
        :title="'被拒收：' + (resubmitRow?.check || '') + '吗'" />
      <el-alert v-if="resubmitRow?.reject" type="error" :closable="false" show-icon style="margin-bottom: 12px"
        :title="'拒收原因：' + resubmitRow.reject" />
      <el-form label-position="top">
        <el-form-item label="补充说明（必填）">
          <el-input v-model="resubmitNote" type="textarea" :rows="2" placeholder="这次补了什么，例如：已绑定候选版本 a91f…7b9d" />
        </el-form-item>
        <el-form-item label="证据（至少 1 个）">
          <EvidenceUpload v-model="resubmitEvidence" :readonly="!canWrite" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="resubmitDlg = false">取消</el-button>
        <el-button type="primary" size="small" @click="doResubmit">提交并转「未回填」</el-button>
      </template>
    </el-dialog>

    <el-dialog v-model="importDlg" title="导入技术检查结果（CSV）" width="720px">
      <el-alert type="info" :closable="false" show-icon style="margin-bottom: 10px"
        title="用于白盒：把接口/技术面检查结果批量导入。列：检查项ID,结果,证据说明。结果取 通过/不通过/部分通过。" />
      <div class="row" style="margin-bottom: 10px">
        <el-button size="small" @click="downloadTemplate">下载模板</el-button>
        <input type="file" accept=".csv" @change="onImportFile" />
        <span class="spacer"></span>
        <span class="hint" v-if="importRows.length">解析到 {{ importRows.length }} 行</span>
      </div>
      <el-table v-if="importRows.length" :data="importRows.slice(0, 8)" size="small" max-height="260">
        <el-table-column prop="检查项ID" label="检查项ID" width="120" />
        <el-table-column prop="结果" label="结果" width="100" />
        <el-table-column prop="证据说明" label="证据说明" min-width="260" show-overflow-tooltip />
        <el-table-column label="校验" width="110">
          <template #default="{ row }">
            <el-tag size="small" :type="row.__ok ? 'success' : 'danger'" effect="plain">{{ row.__ok ? '可导入' : row.__err }}</el-tag>
          </template>
        </el-table-column>
      </el-table>
      <div v-if="importRows.length > 8" class="hint">仅预览前 8 行，共 {{ importRows.length }} 行</div>
      <template #footer>
        <el-button size="small" @click="importDlg = false">取消</el-button>
        <el-button type="primary" size="small" :disabled="!importValidCount" @click="applyImport">
          确认导入 {{ importValidCount }} 条
        </el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import EmptyState from '@/components/EmptyState.vue'
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, logAudit, notify } from '@/stores/app'
import { workspace } from '@/stores/workspace'
import {
  CORE_PACK, GLOBAL_VIEW_TASKS, PACK_ORDER, VIEWS,
  coverageFor, dispatchLoad, enabledPacksOf, viewsForProject,
} from '@/stores/roleviews'
import { parseCsv, toCsv, downloadText } from '@/utils/csv'
import EvidenceUpload from '@/components/EvidenceUpload.vue'
import { dispatches, unverified } from '@/data/tasks'

const router = useRouter()
const st = ref('')
const who = ref('')
const viewFilter = ref('')
const loading = ref(true)
const candidate = '1.0.1'
const missingOpen = ref(false)

// 窄屏（≤900px）走卡片视图，避免表格横向滑动；断点与 theme.css 保持一致
const narrow = ref(typeof window !== 'undefined' && window.matchMedia('(max-width: 900px)').matches)
let mq = null
function onMqChange(e) {
  narrow.value = e.matches
}

onMounted(() => {
  mq = window.matchMedia('(max-width: 900px)')
  narrow.value = mq.matches
  if (mq.addEventListener) mq.addEventListener('change', onMqChange)
  else mq.addListener(onMqChange) // 旧版 Safari
  setTimeout(() => (loading.value = false), 400)
})

onUnmounted(() => {
  if (!mq) return
  if (mq.removeEventListener) mq.removeEventListener('change', onMqChange)
  else mq.removeListener(onMqChange)
  mq = null
})

// 本地可写副本：一键派单后 KPI、进度与表格立即变化（演示环境不落库）
// 直接引用共享数据（不再拷贝），这样 /my-tasks 等页面能实时闭环
const rows = ref(dispatches)

// ---------- 拒收重交 ----------
const resubmitDlg = ref(false)
const resubmitRow = ref(null)
const resubmitNote = ref('')
const resubmitEvidence = ref([])

function openResubmit(row) {
  resubmitRow.value = row
  resubmitNote.value = ''
  resubmitEvidence.value = []
  resubmitDlg.value = true
}

function doResubmit() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能重交')
  const r = resubmitRow.value
  if (!r) return
  if (!resubmitNote.value.trim()) return ElMessage.warning('请填写补充说明')
  if (!resubmitEvidence.value.length) return ElMessage.warning('重交必须附证据（没有证据的判定无效）')
  r.status = '未回填'
  r.reject = ''
  r.evidence = resubmitEvidence.value.map((e) => e.name).join('、')
  logAudit('重交派单证据', r.id, `${resubmitNote.value.trim()}（证据 ${resubmitEvidence.value.length} 个）`)
  notify('已重新提交证据', 'success', `${r.id} 转「未回填」，等待复验`, '/dispatch')
  ElMessage.success('已重交，状态为「未回填」')
  resubmitDlg.value = false
}

// ---------- 技术检查结果导入 ----------
const importDlg = ref(false)
const importRows = ref([])

function downloadTemplate() {
  const tpl = toCsv(
    [{ 检查项ID: 'DSP-017', 结果: '通过', 证据说明: '监听进程存活 + 失败告警日志' }],
    [{ key: '检查项ID', label: '检查项ID' }, { key: '结果', label: '结果' }, { key: '证据说明', label: '证据说明' }],
  )
  downloadText(tpl, '技术检查结果_模板.csv')
}

function onImportFile(ev) {
  const f = ev.target.files?.[0]
  if (!f) return
  if (f.size > 2 * 1024 * 1024) {
    ElMessage.warning('文件超过 2MB，请拆分后导入')
    ev.target.value = ''
    return
  }
  const reader = new FileReader()
  reader.onload = () => {
    const rows = parseCsv(String(reader.result || ''))
    const validResults = ['通过', '不通过', '部分通过']
    importRows.value = rows.map((r) => {
      const id = String(r['检查项ID'] || '').trim()
      const res = String(r['结果'] || '').trim()
      const note = String(r['证据说明'] || '').trim()
      const exists = rows0().some((d) => d.id === id)
      let err = ''
      if (!id) err = '缺ID'
      else if (!exists) err = 'ID不存在'
      else if (!validResults.includes(res)) err = '结果非法'
      else if (!note) err = '缺证据说明'
      return { ...r, __ok: !err, __err: err }
    })
    ElMessage.success(`解析完成：${importRows.value.length} 行`)
  }
  reader.readAsText(f, 'utf-8')
  ev.target.value = ''
}

function rows0() {
  return rows.value
}

const importValidCount = computed(() => importRows.value.filter((r) => r.__ok).length)

function applyImport() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能导入')
  const ok = importRows.value.filter((r) => r.__ok)
  if (!ok.length) return
  ok.forEach((r) => {
    const row = rows.value.find((d) => d.id === String(r['检查项ID']).trim())
    if (!row) return
    // 红队发现：CSV 只有文字，没有文件与哈希；不能直接算「已回填」
    row.status = '待补证据'
    row.verdict = String(r['结果']).trim()
    row.evidence = '导入(文本·无哈希)：' + String(r['证据说明']).trim()
    row.evidenceKind = 'text'
    row.at = new Date().toLocaleString('zh-CN', { hour12: false }).replace(/\//g, '-')
  })
  logAudit('导入技术检查结果', `${ok.length} 条`, 'CSV 导入（文本证据，无文件哈希）')
  notify('技术检查结果已导入', 'success', `${ok.length} 条转「已回填」`, '/dispatch')
  ElMessage.success(`已导入 ${ok.length} 条`)
  importDlg.value = false
  importRows.value = []
}

// ---------- 项目扩展包 → 参与派单的视角 ----------
// 当前项目：app.project 是项目 id；项目被清空时退回第一个项目，仍没有则按「仅核心」降级
const currentProject = computed(
  () => workspace.projects.find((p) => p.id === app.project) || workspace.projects[0] || null,
)
// 启用的包：rolepacks.js / 项目 packs 缺失时，enabledPacksOf 内部已降级为「仅核心」
const enabled = computed(() => enabledPacksOf(currentProject.value))
const enabledPacksCount = computed(() => (enabled.value || []).length)
const enabledLabel = computed(() => enabled.value.join(' + '))
const disabledPacks = computed(() => PACK_ORDER.filter((p) => !enabled.value.includes(p)))
const coverage = computed(() => coverageFor(enabled.value))
const load = computed(() => dispatchLoad(rows.value, enabled.value))

// 按视角筛选：只列已启用包的视角，避免选到根本不参与派单的角色
const viewOptions = computed(() => VIEWS.filter((v) => enabled.value.includes(v.pack)))

function viewInfo(key) {
  return VIEWS.find((v) => v.key === key) || { key, name: key, pack: CORE_PACK, desc: '' }
}

function viewName(key) {
  return viewInfo(key).name
}

/** 视角 chip 的 title：视角名 + 所属包（+ 判据说明） */
function viewTitle(key) {
  const v = viewInfo(key)
  return `${v.name} · 所属包：${v.pack}${v.desc ? ` · ${v.desc}` : ''}`
}

/** 某个检查项在本项目下需要的视角（已按扩展包开关过滤） */
function viewsForRow(row) {
  return viewsForProject(row, enabled.value)
}
const selected = ref([])

function onSelect(list) {
  selected.value = list || []
}

function clearSel() {
  selected.value = []
}

// 窄屏卡片与表格共用 selected：按 id 判定，避免对象引用差异
function isSelected(row) {
  return selected.value.some((r) => r.id === row.id)
}

function toggleRow(row) {
  const i = selected.value.findIndex((r) => r.id === row.id)
  if (i >= 0) selected.value.splice(i, 1)
  else selected.value.push(row)
}

/** 全选当前筛选结果（不是当前页） */
function selectFiltered() {
  selected.value = [...filtered.value]
  ElMessage.success(`已全选当前筛选结果：${filtered.value.length} 项（跨页生效）`)
}

const kpi = computed(() => {
  const list = rows.value
  return {
    total: list.length,
    assigned: list.filter((d) => d.status !== '未派').length,
    filled: list.filter((d) => d.status === '已回填').length,
    rejected: list.filter((d) => d.status === '拒收').length,
    unfilled: list.filter((d) => ['未派', '未回填'].includes(d.status)).length,
  }
})

// 覆盖判据：全部回填才算受理；拒收/未派/未回填都属于缺项（未回填 = 未检查）
const coverageComplete = computed(() => kpi.value.total > 0 && kpi.value.filled === kpi.value.total)
const missingTotal = computed(() => kpi.value.total - kpi.value.filled)
const coverageText = computed(() =>
  coverageComplete.value
    ? `覆盖完整：${kpi.value.total} / ${kpi.value.total} 项已回填，报告可受理`
    : `报告不受理：已回填 ${kpi.value.filled} / ${kpi.value.total}，缺 ${missingTotal.value} 项`,
)

/** 抽屉数据：未派 / 未回填 / 拒收 全部列出，不得沉默 */
const missingRows = computed(() =>
  rows.value.filter((d) => ['未派', '未回填', '拒收', '待补证据'].includes(d.status)),
)

function missReason(row) {
  if (row.status === '拒收') return row.reject || '证据不合规（422），需重新提交'
  if (row.status === '未派') return '尚未派发：无执行方，必须补派单'
  return '已派发但未回填：视为未检查'
}

function goHandle(row) {
  if (row.status === '拒收') router.push('/findings')
  else router.push('/tasks')
}

const assignees = computed(() => [...new Set(rows.value.map((d) => d.to))])

const filtered = computed(() =>
  rows.value.filter((d) => {
    if (st.value && d.status !== st.value) return false
    if (who.value && d.to !== who.value) return false
    // 按视角筛选：命中该视角的派单项（视角同样受项目扩展包开关约束）
    if (viewFilter.value && !viewsForRow(d).includes(viewFilter.value)) return false
    return true
  }),
)

// ---------- 分页 ----------
const page = ref(1)
const size = ref(20)
const pageCount = computed(() => Math.max(1, Math.ceil(filtered.value.length / size.value)))
const paged = computed(() => {
  const start = (page.value - 1) * size.value
  return filtered.value.slice(start, start + size.value)
})
watch([st, who, viewFilter], () => (page.value = 1))
watch(size, () => (page.value = 1))
watch(pageCount, (n) => {
  if (page.value > n) page.value = n
})
// 项目切换 / 包被关掉后，清掉已不在选项里的视角筛选，避免"筛选后永远 0 条"
watch(enabled, () => {
  if (viewFilter.value && !viewOptions.value.some((v) => v.key === viewFilter.value)) {
    viewFilter.value = ''
  }
})

function statusType(s) {
  if (s === '待补证据') return 'warning'
  return s === '已回填' ? 'success' : s === '拒收' ? 'danger' : s === '未回填' ? 'warning' : 'info'
}

/** 卡片里的判定结果配色：与状态语义一致，弱化“—/部分通过” */
function verdictClass(row) {
  if (row.verdict === '不通过') return 'd-verdict bad'
  if (row.verdict === '通过') return 'd-verdict ok'
  return 'd-verdict muted'
}

/** 隐藏技术编码时，去掉检查项前的 BSL-XXX 前缀，只留甲方能读懂的描述 */
function checkFormatter(row) {
  return app.showCodes ? row.check : row.check.replace(/^BSL-\d+\s*/, '')
}

async function confirmBox(message, title, confirmText) {
  try {
    await ElMessageBox.confirm(message, title, {
      type: 'warning',
      confirmButtonText: confirmText,
      cancelButtonText: '取消',
    })
    return true
  } catch {
    return false
  }
}

async function assignAll() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能派单')
  const pending = rows.value.filter((d) => d.status === '未派').length
  // 已无未派项：直接告知，不弹确认框（避免空确认）
  if (!pending) return ElMessage.info('没有需要派单的项')
  const ok = await confirmBox(
    `将按系统生成的范围对候选 ${candidate} 派发剩余 ${pending} 个检查项。AI 不能自选或跳过范围，确认继续？`,
    '一键派单 · 二次确认',
    '确认派单',
  )
  if (!ok) return
  rows.value.forEach((d) => {
    if (d.status === '未派') d.status = '未回填'
  })
  ElMessage.success(`已派单 ${pending} 项（演示）`)
  notify(`候选 ${candidate} 已派单 ${pending} 项`, 'info', '派单范围由系统生成，AI 不能自选', '/dispatch')
  logAudit('派单', candidate, `${pending} 项`)
}

async function batchReceipt() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能批量回执')
  if (selected.value.length) {
    const n = selected.value.length
    const pendingSel = selected.value.filter((r) => ['未派', '未回填'].includes(r.status)).length
    if (pendingSel > 0) {
      const ok = await confirmBox(
        `选中的 ${n} 项里有 ${pendingSel} 项未回填，提交后报告将不受理。是否继续？`,
        '批量回执 · 选中项',
        '仍然提交',
      )
      if (!ok) return
    } else {
      const ok = await confirmBox(`确认对选中的 ${n} 项提交回执？`, '批量回执 · 选中项', '确认提交')
      if (!ok) return
    }
    logAudit(pendingSel > 0 ? '批量回执(选中·不完整)' : '批量回执(选中)', candidate, `${n} 项；无证据项保持「未回填」`)
    notify(`已提交 ${n} 项回执`, pendingSel > 0 ? 'warning' : 'success', '回执只记录送达，不代表判定通过', '/dispatch')
    // 回执只代表"已送达/已收取"，不等于"已回填"：
    // 没有证据的项最多推进到「未回填」，绝不允许零证据变成「已回填」
    selected.value.forEach((r) => {
      if (['未派', '未回填'].includes(r.status)) r.status = '未回填'
    })
    clearSel()
    return
  }
  const list = filtered.value
  if (!list.length) return ElMessage.info('当前筛选下没有可回执的派单')

  // 覆盖清单校验：未回填（含未派）> 0 时，提交回执即导致报告不受理，必须先明示
  const pendingCount = rows.value.filter((d) => ['未回填', '未派', '待补证据'].includes(d.status)).length
  if (pendingCount > 0) {
    let proceed = false
    try {
      await ElMessageBox.confirm(
        `仍有 ${pendingCount} 项未回填，现在提交回执将导致报告不受理。是否继续？`,
        '批量回执 · 覆盖不完整',
        { type: 'warning', confirmButtonText: '仍然提交', cancelButtonText: '取消' },
      )
      proceed = true
    } catch {
      proceed = false
    }
    if (!proceed) return // 取消：静默返回，不写审计、不发通知

    logAudit('批量回执(不完整)', candidate, `未回填 ${pendingCount} 项`)
    notify('回执不完整', 'warning', `报告不受理：${pendingCount} 项未回填`, '/dispatch')
    ElMessage.warning(`已生成 ${list.length} 条回执（演示）：报告不受理，${pendingCount} 项未回填`)
    return
  }

  const ok = await confirmBox(
    `将对当前筛选的 ${list.length} 条派单生成回执记录（只记录送达，不改变判定与证据），确认继续？`,
    '批量回执 · 二次确认',
    '确认回执',
  )
  if (!ok) return
  ElMessage.success(`已生成 ${list.length} 条回执（演示）`)
  notify(`候选 ${candidate} 批量回执 ${list.length} 条`, 'success', '回执只记录送达，不代表判定通过', '/dispatch')
  logAudit('批量回执', candidate, `${list.length} 条`)
}
</script>

<style scoped>
.view-grid { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 10px; }
@media (max-width: 900px) { .view-grid { grid-template-columns: repeat(2, minmax(0, 1fr)); } }
.view-cell { border: 1px solid var(--ah-border); border-radius: 8px; padding: 8px 10px; background: #fff; }
.view-cell.none { opacity: .55; }
.view-cell.done { border-color: #bbf7d0; background: #f7fef9; }
.view-name { font-size: 12.5px; font-weight: 600; margin-bottom: 6px; }
.view-desc { font-size: 11px; color: #9ca3af; margin-top: 5px; line-height: 1.5; }
/* 扩展包视角的包名小徽标：一眼看出这个格子为什么会出现 */
.view-pack {
  display: inline-block;
  margin-left: 4px;
  padding: 0 5px;
  border: 1px solid var(--ah-border);
  border-radius: 999px;
  font-size: 10.5px;
  font-weight: 500;
  color: var(--ah-text-3);
  background: #f8fafc;
}
/* 未启用包折叠成一行：不隐藏信息，但也不占视角格子 */
.view-off {
  margin-top: 8px;
  padding: 6px 10px;
  border: 1px dashed var(--ah-border);
  border-radius: 8px;
  font-size: 12px;
  line-height: 1.6;
  color: var(--ah-text-3);
  background: #fafafa;
}
.view-off.all {
  color: var(--ah-ok);
  border-color: #bbf7d0;
  background: #f7fef9;
}
.pack-on { margin-right: 2px; }

.cov-card {
  padding: 12px 14px;
  margin-bottom: 14px;
  border: 1px solid var(--ah-border);
  border-radius: 10px;
  background: #f8fafc;
}
.cov-card.ok {
  border-color: #bbf7d0;
  background: #f5fdf8;
}
.cov-card.bad {
  border-color: #fecaca;
  background: #fff7f7;
}
.cov-head {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
}
.cov-head .t {
  font-size: 13px;
  font-weight: 600;
}
.cov-head .s {
  font-size: 12px;
  color: var(--ah-text-3);
}
.cov-verdict {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-top: 8px;
  font-size: 17px;
  font-weight: 700;
  letter-spacing: 0.2px;
  line-height: 1.5;
}
.cov-verdict.ok {
  color: var(--ah-ok);
}
.cov-verdict.bad {
  color: var(--ah-danger);
}
.cov-note {
  margin-top: 3px;
  font-size: 12px;
  line-height: 1.7;
  color: var(--ah-text-2);
}
.cov-card.bad .cov-note {
  color: #b91c1c;
}
.cov-note.ok {
  color: var(--ah-text-2);
}
.cov-metrics {
  margin-top: 10px;
  gap: 10px;
}
.cov-m {
  display: flex;
  align-items: baseline;
  gap: 8px;
  padding: 7px 12px;
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  background: #fff;
}
.cov-m .k {
  font-size: 12px;
  color: var(--ah-text-2);
}
.cov-m .v {
  margin-left: auto;
  font-size: 18px;
  font-weight: 700;
}
.cov-m .v small {
  margin-left: 3px;
  font-size: 12px;
  font-weight: 500;
  color: var(--ah-text-3);
}
.cov-m .v.ok {
  color: var(--ah-ok);
}
.cov-m .v.bad {
  color: var(--ah-danger);
}
.cov-m .v.warn {
  color: var(--ah-warn);
}
.code-bar {
  margin-bottom: 10px;
  padding: 6px 12px;
  border: 1px dashed var(--ah-border);
  border-radius: 8px;
  background: #f8fafc;
}
.pager-wrap {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 6px;
  margin-top: 14px;
}.pager-wrap :deep(.el-pagination) {
  justify-content: center;
}
.pager-text {
  color: var(--ah-text-2);
  font-size: 12px;
}

/* ---------- 窄屏卡片视图（仅 ≤900px 渲染） ---------- */
.dispatch-cards {
  position: relative;
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-height: 110px;
}
.d-card {
  display: flex;
  align-items: flex-start;
  gap: 4px;
  padding: 12px;
  background: #fff;
  border: 1px solid var(--ah-border);
  border-radius: 10px;
}
.d-card.is-selected {
  border-color: #93c5fd;
  box-shadow: 0 0 0 2px rgba(37, 99, 235, 0.08);
}
.card-check {
  flex: 0 0 44px;
  width: 44px;
  height: 44px;
  margin-right: 0;
}
.d-body {
  flex: 1;
  min-width: 0;
}
.d-top {
  display: flex;
  align-items: flex-start;
  gap: 8px;
}
.d-check {
  flex: 1;
  min-width: 0;
  font-size: 13.5px;
  font-weight: 600;
  line-height: 1.55;
  color: var(--ah-text);
  overflow-wrap: anywhere;
}
.d-status {
  flex: 0 0 auto;
}
.d-meta {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 2px 6px;
  margin-top: 6px;
  font-size: 12.5px;
  line-height: 1.6;
  color: var(--ah-text-2);
}
.d-meta-item {
  display: inline-flex;
  align-items: center;
  min-width: 0;
}
.d-k {
  margin-right: 4px;
  color: var(--ah-text-3);
}
.d-dot {
  color: var(--ah-text-3);
}
.d-foot {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 6px 8px;
  margin-top: 6px;
  padding-top: 6px;
  border-top: 1px dashed var(--ah-border);
  font-size: 12px;
  color: var(--ah-text-2);
}
.d-time {
  margin-left: auto;
  white-space: nowrap;
}
.d-verdict.bad {
  color: var(--ah-danger);
  font-weight: 600;
}
.d-verdict.ok {
  color: var(--ah-ok);
  font-weight: 600;
}
.d-verdict.muted {
  color: var(--ah-text-3);
}

@media (max-width: 900px) {
  /* 工具栏三键在窄屏整行换行，触控目标 ≥ 44px */
  .dispatch-actions {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    width: 100%;
    margin-left: 0 !important;
  }
  .dispatch-actions :deep(.el-button) {
    min-height: 44px;
    margin-left: 0;
  }
  /* 下方「未验证项」表格不撑宽网格，横向滚动收在表格内部 */
  .bottom-grid {
    grid-template-columns: minmax(0, 1fr) !important;
  }
  .bottom-grid > .card {
    min-width: 0;
    overflow: hidden;
  }
}
</style>
