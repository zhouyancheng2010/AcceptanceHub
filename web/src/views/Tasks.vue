<template>
  <div>

    <div class="grid g5">
      <div class="kpi"><div class="k">任务总数</div><div class="v">{{ kpi.total }}</div><div class="f">覆盖 12 个交互维度</div></div>
      <div class="kpi ok"><div class="k">已执行</div><div class="v">{{ kpi.done }}</div><div class="f">未执行 {{ kpi.total - kpi.done }} 条</div></div>
      <div class="kpi ok"><div class="k">通过</div><div class="v">{{ kpi.pass }}</div><div class="f">通过率 {{ kpi.rate }}%</div></div>
      <div class="kpi bad"><div class="k">卡住</div><div class="v">{{ kpi.stuck }}</div><div class="f">每条都已转成缺口</div></div>
      <div class="kpi warn"><div class="k">未执行</div><div class="v">{{ kpi.total - kpi.done }}</div><div class="f">需排期，不许沉默</div></div>
    </div>

    <div class="card" style="margin-top: 12px">
      <div class="card-h">
        <b>任务库</b>
        <span class="sub">判据来自标准 / 客户 / 行业常识，<b>不允许开发自定</b></span>
        <span class="right">
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="bottom">
            <span>
              <el-button size="small" type="primary" :disabled="!canWrite" @click="openRun">
                <el-icon><VideoPlay /></el-icon>发起执行
              </el-button>
            </span>
          </el-tooltip>
        </span>
      </div>

      <div class="row" style="margin-bottom: 12px; flex-wrap: wrap">
        <el-input v-model="kw" placeholder="搜索任务 / 判据 / 编号" size="small" clearable style="width: 240px" />
        <el-select v-model="res" placeholder="结果" size="small" clearable style="width: 120px">
          <el-option v-for="r in ['通过', '卡住', '未执行']" :key="r" :label="r" :value="r" />
        </el-select>
        <el-select v-model="lv" placeholder="级别" size="small" clearable style="width: 100px">
          <el-option v-for="r in ['P0', 'P1']" :key="r" :label="r" :value="r" />
        </el-select>
        <span class="spacer"></span>
        <span class="hint">卡住的任务自动生成缺口草稿，不允许“记在心里”</span>
      </div>

      <div class="row code-bar">
        <span class="hint">
          {{ app.showCodes ? '技术编码已显示（T-01 / F-0004 等内部编号）' : '技术编码已隐藏，可在右上角开启' }}
        </span>
        <span class="spacer"></span>
        <span class="hint">显示技术编码</span>
        <el-switch v-model="app.showCodes" size="small" />
      </div>

      <!-- 桌面 / 平板宽屏：表格（行为不变） -->
      <el-table v-if="!narrow" v-loading="loading" :data="paged" size="small" @row-click="open" @selection-change="onSelect" row-key="id">
        <el-table-column type="selection" width="42" />
        <el-table-column v-if="app.showCodes" prop="id" label="任务ID" width="90" class-name="mono muted" />
        <el-table-column prop="title" label="任务（用户语言）" min-width="260" show-overflow-tooltip />
        <el-table-column prop="dims" label="覆盖维度" width="150" />
        <el-table-column label="级别" width="70">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === 'P0' ? 'danger' : 'warning'" effect="plain">{{ row.level }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="结果" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.result === '通过' ? 'success' : row.result === '卡住' ? 'danger' : 'info'"
                    :effect="row.result === '卡住' ? 'dark' : 'plain'">{{ row.result }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="关联缺口" width="90">
          <template #default="{ row }">
            <span v-if="!row.finding" class="muted">—</span>
            <span v-else-if="app.showCodes" class="mono">{{ row.finding }}</span>
            <el-tag v-else size="small" type="info" effect="plain">已关联</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="at" label="最近执行" width="140" />
        <el-table-column label="证据" width="156">
          <template #default="{ row }">
            <span v-if="evidenceCount(row.evidence)" class="ev-ok">{{ evidenceCount(row.evidence) }} 个 · 已存证</span>
            <span v-else-if="legacyCount(row.legacyEvidence)" class="ev-legacy">历史 {{ legacyCount(row.legacyEvidence) }} 个 · 无哈希</span>
            <span v-else style="color: var(--ah-danger)">缺失</span>
          </template>
        </el-table-column>
        <template #empty>
          <EmptyState title="没有符合条件的任务" desc="调整筛选，或到派单页发起新的检查" />
        </template>
      </el-table>

      <!-- 窄屏（≤900px）：一条任务一张卡，不做横向表格滑动 -->
      <div v-else class="tc-wrap">
        <div class="tc-bar">
          <span class="hint">已选 {{ selected.length }} / 筛选 {{ filtered.length }} 条</span>
          <el-button size="small" :disabled="!canWrite || !filtered.length" @click="selectFiltered">
            全选筛选结果
          </el-button>
          <el-button size="small" type="primary" plain :disabled="!canWrite || !selected.length" @click="batchRun">
            批量执行（{{ selected.length }}）
          </el-button>
        </div>

        <div v-loading="loading" class="tc-list">
          <div v-for="row in paged" :key="row.id" class="task-card">
            <div class="tc-top">
              <span class="tc-check" @click.stop>
                <el-checkbox :model-value="isSel(row)" @change="toggleRow(row)" />
              </span>
              <span class="tc-title" role="button" tabindex="0"
                    @click="open(row)" @keydown.enter.prevent="open(row)">
                <span v-if="app.showCodes" class="mono muted tc-id">{{ row.id }}</span>
                <span class="tc-name">{{ row.title }}</span>
              </span>
              <el-tag class="tc-res" size="small"
                      :type="row.result === '通过' ? 'success' : row.result === '卡住' ? 'danger' : 'info'"
                      :effect="row.result === '卡住' ? 'dark' : 'plain'">{{ row.result }}</el-tag>
            </div>

            <div class="tc-meta">
              <span class="tc-dim">{{ row.dims }}</span>
              <span class="tc-dot">·</span>
              <el-tag size="small" :type="row.level === 'P0' ? 'danger' : 'warning'" effect="plain">{{ row.level }}</el-tag>
              <span class="tc-dot">·</span>
              <span v-if="!row.finding" class="muted">关联缺口 —</span>
              <span v-else-if="app.showCodes" class="mono">关联缺口 {{ row.finding }}</span>
              <span v-else>关联缺口 已关联</span>
            </div>

            <div class="tc-bot">
              <span class="tc-at">
                <span class="tc-when">最近 {{ row.at }}</span>
                <span v-if="evidenceCount(row.evidence)" class="ev-ok">{{ evidenceCount(row.evidence) }} 个 · 已存证</span>
                <span v-else-if="legacyCount(row.legacyEvidence)" class="ev-legacy">历史 {{ legacyCount(row.legacyEvidence) }} 个 · 无哈希</span>
                <span v-else class="ev-missing">证据缺失</span>
              </span>
              <el-button class="tc-view" size="small" plain @click.stop="open(row)">查看</el-button>
            </div>
          </div>

          <EmptyState v-if="!paged.length && !loading" title="没有符合条件的任务" desc="调整筛选，或到派单页发起新的检查" />
        </div>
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

    <el-drawer v-model="drawer" :title="drawerTitle" :size="narrow ? '100%' : '600px'">
      <template v-if="cur">
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="判据">{{ cur.judge }}</el-descriptions-item>
          <el-descriptions-item label="覆盖维度">{{ cur.dims }}</el-descriptions-item>
          <el-descriptions-item label="判据来源">{{ cur.source }}</el-descriptions-item>
          <el-descriptions-item label="级别">{{ cur.level }}</el-descriptions-item>
          <el-descriptions-item label="关联缺口">
            <span v-if="!cur.finding" class="muted">未关联</span>
            <span v-else-if="app.showCodes" class="mono">{{ cur.finding }}</span>
            <span v-else>已关联（技术编码已隐藏）</span>
          </el-descriptions-item>
        </el-descriptions>

        <div class="sec-title">执行记录</div>
        <el-steps v-if="cur.result !== '未执行'" :active="cur.result === '通过' ? 3 : 2" simple>
          <el-step title="准备" />
          <el-step title="执行" />
          <el-step title="取证" />
          <el-step title="判定" />
        </el-steps>
        <div v-else class="hint">尚未执行。未执行的任务必须在报告中列出，不得视为通过。</div>

        <div class="sec-title">证据</div>
        <div v-if="legacyEvidence.length" class="legacy-box">
          <div class="row" style="flex-wrap: wrap">
            <el-tag
              v-for="(e, i) in legacyEvidence" :key="'legacy-' + i"
              size="small" type="warning" effect="light"
            >
              <el-icon><Paperclip /></el-icon>&nbsp;历史证据·无哈希：{{ legacyLabel(e) }}
            </el-tag>
          </div>
          <div class="hint" style="margin-top: 5px">
            历史证据只有文件名，没有 SHA256 与采集时间，不计入有效证据；要闭环请重新上传并重新计算哈希。
          </div>
        </div>
        <EvidenceUpload v-model="cur.evidence" :readonly="!canWrite" />
        <div class="hint" style="margin-top: 6px">
          证据本地计算 SHA256，不传服务器（后端接入后改为流式上传）。
        </div>

        <div class="sec-title">判「卡住」</div>
        <div class="row">
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="top">
            <span>
              <el-button type="danger" plain size="small" :disabled="!canWrite || cur.result === '卡住'" @click="markStuck(cur)">
                判「卡住」
              </el-button>
            </span>
          </el-tooltip>
          <span class="hint">必须至少有 1 个证据 + 理由（≥4 字），并写入审计日志、生成缺口草稿</span>
        </div>

        <div class="sec-title">卡住时会发生什么</div>
        <el-alert type="warning" :closable="false" show-icon
          title="自动生成缺口草稿（事实区预填判据与实际），并派给开发；开发不能改判据。" />
      </template>
    </el-drawer>

    <el-dialog v-model="runDlg" title="发起任务执行" width="560px">
      <el-form :model="form" label-width="92px" size="default">
        <el-form-item label="任务">
          <el-select v-model="form.task" style="width: 100%" placeholder="选择任务">
            <el-option v-for="t in tasks" :key="t.id" :label="app.showCodes ? t.id + ' ' + t.title : t.title" :value="t.id" />
          </el-select>
        </el-form-item>
        <el-form-item label="执行人">
          <el-radio-group v-model="form.who">
            <el-radio-button value="黑盒AI">黑盒AI</el-radio-button>
            <el-radio-button value="白盒AI">白盒AI</el-radio-button>
            <el-radio-button value="我">我</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item label="候选版本">
          <el-input v-model="form.cand" disabled />
        </el-form-item>
        <el-form-item label="结果">
          <el-radio-group v-model="form.result">
            <el-radio-button value="通过">通过</el-radio-button>
            <el-radio-button value="卡住">卡住</el-radio-button>
            <el-radio-button value="不适用">不适用</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item label="证据">
          <EvidenceUpload v-model="runEvidence" />
        </el-form-item>
      </el-form>
      <div class="hint">判「通过」或「卡住」都必须先上传至少 1 个证据（本地算 SHA256），否则判定无效；判「卡住」会自动生成缺口，判「不适用」需写理由并走裁剪审批。</div>
      <template #footer>
        <el-button size="small" @click="runDlg = false">取消</el-button>
        <el-tooltip :disabled="canWrite" content="甲方只读" placement="top">
          <span>
            <el-button type="primary" size="small" :disabled="!canWrite" @click="submitRun">提交</el-button>
          </span>
        </el-tooltip>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import EmptyState from '@/components/EmptyState.vue'
import EvidenceUpload from '@/components/EvidenceUpload.vue'
import { computed, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, logAudit, notify } from '@/stores/app'
import { validateEvidence } from '@/utils/file-hash'
import { tasks } from '@/data/tasks'

const selected = ref([])

function onSelect(list) {
  selected.value = list || []
}

// ---------- 窄屏判定（≤900px 与 theme.css 断点一致），卡片视图与表格共用同一份数据/选择 ----------
const NARROW_QUERY = '(max-width: 900px)'
const narrow = ref(typeof window !== 'undefined' && window.matchMedia(NARROW_QUERY).matches)
let mql = null

function onNarrowChange(e) {
  narrow.value = e.matches
}

onMounted(() => {
  mql = window.matchMedia(NARROW_QUERY)
  narrow.value = mql.matches
  if (mql.addEventListener) mql.addEventListener('change', onNarrowChange)
  else if (mql.addListener) mql.addListener(onNarrowChange)
})

onUnmounted(() => {
  if (!mql) return
  if (mql.removeEventListener) mql.removeEventListener('change', onNarrowChange)
  else if (mql.removeListener) mql.removeListener(onNarrowChange)
  mql = null
})

// 卡片多选：与表格 @selection-change 共用 selected（同一批 row 引用，跨页全选同样生效）
function isSel(row) {
  return selected.value.some((r) => r.id === row.id)
}

function toggleRow(row) {
  if (isSel(row)) selected.value = selected.value.filter((r) => r.id !== row.id)
  else selected.value = [...selected.value, row]
}

function selectFiltered() {
  selected.value = [...filtered.value]
  ElMessage.success(`已全选当前筛选结果：${filtered.value.length} 条（跨页生效）`)
}

async function batchRun() {
  if (!selected.value.length) return
  const n = selected.value.length
  let exec = '黑盒AI'
  try {
    const r = await ElMessageBox.prompt(
      `将对选中的 ${n} 个任务批量发起执行（结果默认「未执行」，需逐条回填证据）。执行人：`,
      '批量执行',
      { inputPlaceholder: '黑盒AI / 白盒AI / 我', inputValue: '黑盒AI' },
    )
    exec = (r.value || '黑盒AI').trim()
  } catch {
    return
  }
  selected.value.forEach((t) => {
    t.result = '未执行'
    t.at = '—'
    t.evidence = t.evidence || []
  })
  logAudit('批量执行任务', `${n} 个`, `执行人=${exec}`)
  notify('任务已批量派发执行', 'info', `${n} 个任务 → ${exec}（需逐条回填证据）`, '/tasks')
  ElMessage.success(`已批量发起 ${n} 个任务，等待回填`)
  selected.value = []
}

const kw = ref('')
const res = ref('')
const lv = ref('')
const loading = ref(true)
const drawer = ref(false)
const runDlg = ref(false)
const cur = ref(null)
const runEvidence = ref([])

const form = reactive({ task: 'T-01', who: '黑盒AI', cand: '1.0.1', result: '通过' })

onMounted(() => setTimeout(() => (loading.value = false), 500))

// 证据统一为对象：{ name, size, type, sha256, at, source }
// mock 遗留的纯文件名（字符串）拆到 legacyEvidence，只读展示为「历史证据·无哈希」，绝不伪造哈希
function isStored(e) {
  return !!e && typeof e === 'object' && !!e.sha256 && !!e.at
}
function splitEvidence(list) {
  const arr = list || []
  return { evidence: arr.filter(isStored), legacyEvidence: arr.filter((e) => !isStored(e)) }
}
function evidenceCount(list) {
  return (list || []).filter(isStored).length
}
function legacyCount(list) {
  return (list || []).length
}
function legacyLabel(e) {
  return typeof e === 'string' ? e : e?.name || '未命名'
}

// 本地可写副本：提交/判卡住后 KPI 与表格立即反映（演示环境不落库）
const rows = ref(tasks.map((t) => ({ ...t, ...splitEvidence(t.evidence) })))

const legacyEvidence = computed(() => cur.value?.legacyEvidence || [])

const kpi = computed(() => {
  const total = rows.value.length
  const done = rows.value.filter((t) => t.result !== '未执行').length
  const pass = rows.value.filter((t) => t.result === '通过').length
  return {
    total,
    done,
    pass,
    stuck: rows.value.filter((t) => t.result === '卡住').length,
    rate: total ? Math.round((pass / total) * 100) : 0,
  }
})

const filtered = computed(() =>
  rows.value.filter((t) => {
    if (kw.value && !(t.id + t.title + t.judge).includes(kw.value)) return false
    if (res.value && t.result !== res.value) return false
    if (lv.value && t.level !== lv.value) return false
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
watch([kw, res, lv], () => (page.value = 1))
watch(size, () => (page.value = 1))
watch(pageCount, (n) => {
  if (page.value > n) page.value = n
})

const drawerTitle = computed(() => {
  if (!cur.value) return ''
  return (app.showCodes ? cur.value.id + ' · ' : '') + cur.value.title
})

function nowText() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

function open(row) {
  cur.value = row
  drawer.value = true
}

function openRun() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能发起执行')
  runDlg.value = true
}

/** 高风险操作统一入口：理由必填（≥4 字），取消静默返回 */
async function askReason(title, message, confirmText, placeholder) {
  try {
    const { value } = await ElMessageBox.prompt(message, title, {
      confirmButtonText: confirmText,
      cancelButtonText: '取消',
      inputType: 'textarea',
      inputPlaceholder: placeholder,
      inputValidator: (v) => (String(v || '').trim().length >= 4 ? true : '理由至少 4 个字'),
    })
    return String(value).trim()
  } catch {
    return ''
  }
}

async function submitRun() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能提交执行结果')
  const target = rows.value.find((t) => t.id === form.task)
  if (!target) return ElMessage.warning('请先选择任务')
  const stuck = form.result === '卡住'
  // 通过 / 卡住都必须留证：没有证据的判定无效（标准 §9.3）
  if (stuck || form.result === '通过') {
    const check = validateEvidence(runEvidence.value)
    if (!check.ok) {
      return ElMessage.warning(
        stuck ? '卡住也要留证，否则无法复现：请先上传至少 1 个证据' : '通过也要留证，否则无法复核：请先上传至少 1 个证据',
      )
    }
  }
  const reason = await askReason(
    stuck ? '判「卡住」· 二次确认' : '发起执行 · 二次确认',
    stuck
      ? '判「卡住」会自动生成缺口草稿并派给开发。请填写卡住的理由（至少 4 个字），该理由将写入审计日志。'
      : '提交会写入执行记录与证据哈希。请填写执行依据或备注（至少 4 个字），该理由将写入审计日志。',
    stuck ? '确认判卡住' : '确认提交',
    stuck ? '例如：导入成功但无任何提示，用户无法判断是否完成' : '例如：按判据重跑 1.0.1，截图与响应已留存',
  )
  if (!reason) return

  target.evidence = [...(target.evidence || []), ...runEvidence.value]
  target.result = form.result
  target.at = nowText()
  runDlg.value = false
  runEvidence.value = []
  ElMessage.success(stuck ? `已判「卡住」，缺口草稿待生成` : `已提交任务 ${form.task} 执行结果`)
  notify(
    stuck ? `任务 ${form.task} 已判「卡住」` : `任务 ${form.task} 执行结果：${form.result}`,
    stuck ? 'danger' : 'success',
    reason,
    stuck ? '/findings' : '/tasks',
  )
  logAudit(stuck ? '判卡住' : '发起执行', form.task, reason)
}

async function markStuck(row) {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能判卡住')
  if (!evidenceCount(row.evidence)) {
    return ElMessage.warning('卡住也要留证，否则无法复现：请先在「证据」中上传至少 1 个证据')
  }
  const reason = await askReason(
    '判「卡住」· 二次确认',
    `确认将任务「${row.title}」判为「卡住」？将生成缺口草稿并派给开发。请填写理由（至少 4 个字）。`,
    '确认判卡住',
    '例如：执行到第 2 步无响应，日志与截图已留存',
  )
  if (!reason) return
  row.result = '卡住'
  row.at = nowText()
  ElMessage.success('已判「卡住」，缺口草稿待生成')
  notify(`任务 ${row.id} 已判「卡住」`, 'danger', reason, '/findings')
  logAudit('判卡住', row.id, reason)
}
</script>

<style scoped>
.legacy-box {
  border: 1px dashed #f5c76b;
  border-radius: 8px;
  background: #fffbeb;
  padding: 8px 10px;
  margin-bottom: 8px;
}
.ev-ok {
  color: #15803d;
  font-size: 12px;
}
.ev-legacy {
  color: #b45309;
  background: #fffbeb;
  border: 1px solid #fde68a;
  border-radius: 4px;
  padding: 1px 6px;
  font-size: 12px;
  white-space: nowrap;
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
}
.pager-wrap :deep(.el-pagination) {
  justify-content: center;
}
.pager-text {
  color: var(--ah-text-2);
  font-size: 12px;
}

/* ---------- 窄屏卡片视图（一条任务一张卡） ---------- */
.tc-wrap {
  min-width: 0;
}
.tc-bar {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-bottom: 10px;
}
.tc-bar .hint {
  flex: 1 1 100%;
}
/* 触控目标 ≥44px（工具条按钮） */
.tc-bar :deep(.el-button) {
  min-height: 44px;
  flex: 1 1 0;
  min-width: 0;
  margin-left: 0;
}
.tc-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
  min-height: 96px;
}
.task-card {
  display: flex;
  flex-direction: column;
  gap: 8px;
  background: #fff;
  border: 1px solid var(--ah-border);
  border-radius: 10px;
  padding: 12px;
  min-width: 0;
}
.tc-top {
  display: flex;
  align-items: center;
  gap: 8px;
  min-width: 0;
}
/* 复选框：44×44 触控区，视觉大小保持轻量 */
.tc-check {
  flex: 0 0 auto;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 44px;
  height: 44px;
  margin-left: -8px;
}
.tc-check :deep(.el-checkbox) {
  width: 44px;
  height: 44px;
  margin-right: 0;
  padding: 0;
  justify-content: center;
}
.tc-check :deep(.el-checkbox__inner) {
  width: 18px;
  height: 18px;
}
.tc-check :deep(.el-checkbox__inner::after) {
  top: 2px;
  left: 6px;
  height: 9px;
  width: 4px;
}
.tc-title {
  flex: 1 1 auto;
  min-width: 0;
  min-height: 44px;
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 14px;
  font-weight: 600;
  color: var(--ah-text);
  line-height: 1.5;
  cursor: pointer;
  overflow-wrap: anywhere;
}
.tc-title:active {
  color: var(--ah-primary);
}
.tc-id {
  flex: 0 0 auto;
  font-weight: 500;
}
.tc-name {
  min-width: 0;
}
.tc-res {
  flex: 0 0 auto;
}
.tc-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
  padding-left: 44px;
  font-size: 12px;
  line-height: 1.7;
  color: var(--ah-text-2);
  overflow-wrap: anywhere;
}
.tc-dim {
  min-width: 0;
}
.tc-dot {
  color: var(--ah-text-3);
}
.tc-bot {
  display: flex;
  align-items: center;
  flex-wrap: nowrap;
  gap: 8px;
  min-width: 0;
}
.tc-at {
  flex: 1 1 auto;
  min-width: 0;
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 4px;
  font-size: 12px;
  line-height: 1.7;
  color: var(--ah-text-3);
  overflow-wrap: anywhere;
}
.tc-when {
  white-space: nowrap;
}
/* 「查看」按钮：44px 触控目标 */
.tc-view {
  flex: 0 0 auto;
  min-height: 44px;
  min-width: 76px;
}
.ev-missing {
  color: var(--ah-danger);
}
/* 卡片内标签配色与表格 / 其他页面一致（显式配色，不依赖组件库默认变量） */
.task-card :deep(.el-tag.el-tag--danger) {
  background: #fee2e2 !important;
  color: #b91c1c !important;
  border-color: #fca5a5 !important;
}
.task-card :deep(.el-tag.el-tag--warning) {
  background: #fef3c7 !important;
  color: #b45309 !important;
  border-color: #fcd34d !important;
}
.task-card :deep(.el-tag.el-tag--success) {
  background: #dcfce7 !important;
  color: #15803d !important;
  border-color: #86efac !important;
}
.task-card :deep(.el-tag.el-tag--info) {
  background: #f3f4f6 !important;
  color: #4b5563 !important;
  border-color: #d1d5db !important;
}
</style>
