<template>
  <div>

    <div class="card">
      <div class="card-h">
        <b>缺口账本</b>
        <span class="sub">一条记录三段授权：事实区（测试）· 责任区（开发）· 裁决区（验收方）</span>
        <span class="right">
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="bottom">
            <span>
              <el-button type="primary" size="small" :disabled="!canWrite" @click="openCreate">
                <el-icon><Plus /></el-icon>登记缺口
              </el-button>
          <el-button size="small" :disabled="!canWrite || !selected.length" @click="batchAssign">
            批量分派（{{ selected.length }}）
          </el-button>
          <el-button size="small" :disabled="!canWrite" @click="selectAllFiltered">全选筛选结果</el-button>
            </span>
          </el-tooltip>
        </span>
      </div>

      <div class="row" style="margin-bottom: 12px; flex-wrap: wrap">
        <el-input v-model="kw" placeholder="搜索标题 / 编号 / 能力" size="small" clearable style="width: 240px" />
        <el-select v-model="sev" placeholder="严重度" size="small" clearable style="width: 110px">
          <el-option v-for="s in ['P0', 'P1', 'P2', 'P3']" :key="s" :label="s" :value="s" />
        </el-select>
        <el-select v-model="status" placeholder="状态" size="small" clearable style="width: 130px">
          <el-option v-for="s in statuses" :key="s" :label="s" :value="s" />
        </el-select>
        <el-select v-model="mod" placeholder="模块" size="small" clearable style="width: 120px">
          <el-option v-for="m in modules" :key="m" :label="m" :value="m" />
        </el-select>
        <span class="spacer"></span>
        <span class="hint">P0 未闭环 <b style="color: var(--ah-danger)">{{ p0Open }}</b> 条</span>
      </div>

      <div class="row code-bar">
        <span class="hint">
          {{ app.showCodes ? '技术编码已显示（F-0001 / CAP-AUTH-003 等内部编号）' : '技术编码已隐藏，可在右上角开启' }}
        </span>
        <span class="spacer"></span>
        <span class="hint">显示技术编码</span>
        <el-switch v-model="app.showCodes" size="small" />
      </div>

      <el-table v-if="!narrow" :data="paged" size="small" @row-click="open" style="cursor: pointer" @selection-change="onSelect" row-key="id">
        <el-table-column type="selection" width="42" />
        <el-table-column v-if="app.showCodes" prop="id" label="编号" width="90" class-name="mono muted" />
        <el-table-column prop="title" label="缺口" min-width="280" show-overflow-tooltip />
        <el-table-column label="严重度" width="80">
          <template #default="{ row }">
            <el-tag size="small" :type="row.sev === 'P0' ? 'danger' : row.sev === 'P1' ? 'warning' : 'info'" :effect="row.sev === 'P0' ? 'dark' : 'plain'">
              {{ row.sev }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="100">
          <template #default="{ row }">
            <el-tag size="small" :type="statusType(row.status)" effect="plain">{{ row.status }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="module" label="模块" width="80" />
        <el-table-column prop="source" label="来源" width="110" />
        <el-table-column prop="owner" label="责任人" width="90" />
        <el-table-column prop="fixVer" label="修复版本" width="90" />
        <el-table-column label="证据" width="156">
          <template #default="{ row }">
            <span v-if="evidenceCount(row.evidence)" class="ev-ok">{{ evidenceCount(row.evidence) }} 个 · 已存证</span>
            <span v-else-if="legacyCount(row.legacyEvidence)" class="ev-legacy">历史 {{ legacyCount(row.legacyEvidence) }} 个 · 无哈希</span>
            <span v-else style="color: var(--ah-danger)">缺失</span>
          </template>
        </el-table-column>
        <template #empty>
          <EmptyState title="没有符合条件的缺口" desc="调整筛选条件，或确认该项目是否已完成首次体检" />
        </template>
      </el-table>

      <div v-else class="m-list">
        <div
          v-for="row in paged"
          :key="row.id"
          class="m-card"
          :class="{ 'm-sel': isSelected(row) }"
        >
          <span class="m-ck" @click.stop>
            <el-checkbox
              :model-value="isSelected(row)"
              :aria-label="'选择 ' + row.title"
              @change="(v) => toggleSelect(row, v)"
            />
          </span>
          <div class="m-body" @click="open(row)">
            <div class="m-title">
              <span v-if="app.showCodes" class="m-code mono muted">{{ row.id }}</span>
              <span class="m-text">{{ row.title }}</span>
            </div>
            <div class="m-tags">
              <el-tag
                size="small"
                :type="row.sev === 'P0' ? 'danger' : row.sev === 'P1' ? 'warning' : 'info'"
                :effect="row.sev === 'P0' ? 'dark' : 'plain'"
              >
                {{ row.sev }}
              </el-tag>
              <el-tag size="small" :type="statusType(row.status)" effect="plain">{{ row.status }}</el-tag>
              <span class="m-src">来源 {{ row.source }}</span>
            </div>
            <div class="m-sub">
              <span>模块 {{ row.module }}</span>
              <span class="m-dot">·</span>
              <span>责任人 {{ row.owner }}</span>
              <span class="m-dot">·</span>
              <span>修复版本 {{ row.fixVer }}</span>
              <span class="m-dot">·</span>
              <span :class="evidenceClass(row)">证据 {{ evidenceText(row) }}</span>
            </div>
          </div>
          <el-button class="m-view" type="primary" plain size="small" @click.stop="open(row)">查看</el-button>
        </div>
        <EmptyState
          v-if="!paged.length"
          title="没有符合条件的缺口"
          desc="调整筛选条件，或确认该项目是否已完成首次体检"
        />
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

    <el-drawer v-model="drawer" :title="drawerTitle" size="620px">
      <template v-if="cur">
        <el-alert
          v-if="cur.status === '待复验'"
          type="warning" :closable="false" show-icon style="margin-bottom: 12px"
          title="已修复，待复验：必须换候选版本、且用同一判据重跑，否则不算闭环。"
        />
        <el-descriptions :column="2" border size="small">
          <el-descriptions-item label="严重度">{{ cur.sev }}</el-descriptions-item>
          <el-descriptions-item label="状态">{{ cur.status }}</el-descriptions-item>
          <el-descriptions-item label="模块">{{ cur.module }}</el-descriptions-item>
          <el-descriptions-item v-if="app.showCodes" label="关联能力">{{ cur.cap }}</el-descriptions-item>
          <el-descriptions-item label="来源">{{ cur.source }}</el-descriptions-item>
          <el-descriptions-item label="责任人">{{ cur.owner }}</el-descriptions-item>
          <el-descriptions-item label="依据规则">{{ cur.rule }}</el-descriptions-item>
          <el-descriptions-item label="修复版本">{{ cur.fixVer }}</el-descriptions-item>
        </el-descriptions>

        <div class="sec-title">事实区（白盒 / 黑盒可写）</div>
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="现象">{{ cur.facts }}</el-descriptions-item>
          <el-descriptions-item label="期望">{{ cur.expect }}</el-descriptions-item>
          <el-descriptions-item label="实际">{{ cur.actual }}</el-descriptions-item>
        </el-descriptions>

        <div class="sec-title">责任区（仅开发可写）</div>
        <div class="card" style="padding: 12px">
          <div class="row">
            <span class="muted" style="font-size: 12px">修复说明 / 修复证据 / 修复版本</span>
            <span class="spacer"></span>
            <el-tag size="small" type="info" effect="plain">只读演示</el-tag>
          </div>
          <div class="hint" style="margin-top: 6px">
            开发 AI 可写本区；不可写结论、不可改证据、不可关闭记录（否则 403）。
          </div>
        </div>

        <div class="sec-title">证据包</div>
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
        <EvidenceUpload
          v-model="cur.evidence"
          :readonly="!canWrite"
          :project="app.project"
          :candidate="currentCandidateId"
          :target="cur.id"
          @uploaded="onEvidenceUploaded"
        />
        <div class="hint" style="margin-top: 6px">
          证据先在本机算 SHA256，再由服务端复算并返回权威 SHA256；上传失败按 fixes 修正。
        </div>

        <div class="sec-title">状态流转</div>
        <el-steps :active="stepOf(cur.status)" simple style="margin-bottom: 8px">
          <el-step title="待处理" />
          <el-step title="修复中" />
          <el-step title="待复验" />
          <el-step title="已关闭" />
        </el-steps>
        <div class="hint">
          复验必须换版本（候选 SHA 不变不许判已修复）；开发不认可走「争议」，由验收方裁定。
        </div>
        <div class="row" style="margin-top: 10px">
          <el-tooltip :disabled="canWrite" content="甲方只读" placement="top">
            <span>
              <el-button
                v-if="nextStatus(cur.status)"
                type="danger" plain size="small" :disabled="!canWrite"
                @click="advanceStatus(cur)"
              >
                流转为「{{ nextStatus(cur.status) }}」
              </el-button>
            </span>
          </el-tooltip>
          <el-button v-if="!nextStatus(cur.status)" size="small" disabled>已到终态</el-button>
          <span class="hint">状态流转属高风险操作：必须填写理由，并写入审计日志</span>
        </div>
      </template>
    </el-drawer>

    <el-dialog v-model="createDlg" title="登记缺口" width="560px">
      <el-form :model="form" label-width="90px" size="default">
        <el-form-item label="标题"><el-input v-model="form.title" placeholder="一句话说清缺什么" /></el-form-item>
        <el-form-item label="严重度">
          <el-radio-group v-model="form.sev">
            <el-radio-button value="P0">P0</el-radio-button>
            <el-radio-button value="P1">P1</el-radio-button>
            <el-radio-button value="P2">P2</el-radio-button>
            <el-radio-button value="P3">P3</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item label="关联能力"><el-input v-model="form.cap" placeholder="CAP-XXX-000" /></el-form-item>
        <el-form-item label="期望"><el-input v-model="form.expect" type="textarea" :rows="2" /></el-form-item>
        <el-form-item label="证据">
          <EvidenceUpload v-model="newEvidence" />
        </el-form-item>
      </el-form>
      <div class="hint">提交时校验：候选版本、证据哈希、时间、角色四项缺一即拒（422）。</div>
      <template #footer>
        <el-button size="small" @click="createDlg = false">取消</el-button>
        <el-tooltip :disabled="canWrite" content="甲方只读" placement="top">
          <span>
            <el-button type="primary" size="small" :disabled="!canWrite" @click="submitCreate">提交</el-button>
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
import { useRoute } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, logAudit, notify } from '@/stores/app'
import { validateEvidence } from '@/utils/file-hash'
import { findings } from '@/data/mock'
import { workspace } from '@/stores/workspace'

const route = useRoute()
const focusId = String(route.query.id || '')
const kw = ref(String(route.query.kw || ''))
const sev = ref('')
const status = ref('')
const mod = ref('')
const drawer = ref(false)
const cur = ref(null)
const createDlg = ref(false)
const newEvidence = ref([])
const selected = ref([])

// ---------- 窄屏判定：≤900px 用卡片列表，不横向滑表格（不引第三方库） ----------
const narrow = ref(false)
let mq = null
const onMqChange = (e) => (narrow.value = e.matches)
onMounted(() => {
  if (focusId) {
    const hit = findings.find((f) => f.id === focusId)
    if (hit) {
      // 与 open(row) 走同一套归一化：字符串证据拆成 legacyEvidence，绝不把字符串塞给上传组件
      const split = splitEvidence(hit.evidence)
      cur.value = { ...hit, evidence: split.evidence, legacyEvidence: split.legacyEvidence }
      drawer.value = true
    }
  }
  mq = window.matchMedia('(max-width: 900px)')
  narrow.value = mq.matches
  mq.addEventListener('change', onMqChange)
})
onUnmounted(() => {
  if (mq) mq.removeEventListener('change', onMqChange)
  mq = null
})

function onSelect(list) {
  selected.value = list || []
}

// 卡片复选框与表格多选共用同一个 selected 数组（同一批 row 对象），批量分派按钮计数一致
function isSelected(row) {
  return selected.value.includes(row)
}
function toggleSelect(row, val) {
  if (val) {
    if (!isSelected(row)) selected.value = [...selected.value, row]
  } else {
    selected.value = selected.value.filter((r) => r !== row)
  }
}

// 卡片第二行摘要里的证据状态：与表格列口径一致（存量有效 / 历史无哈希 / 缺失）
function evidenceText(row) {
  const n = evidenceCount(row.evidence)
  if (n) return `${n} 个 · 已存证`
  const legacy = legacyCount(row.legacyEvidence)
  if (legacy) return `历史 ${legacy} 个（无哈希）`
  return '缺失'
}
function evidenceClass(row) {
  if (evidenceCount(row.evidence)) return 'ev-ok'
  if (legacyCount(row.legacyEvidence)) return 'ev-legacy'
  return 'ev-miss'
}

function selectAllFiltered() {
  selected.value = [...filtered.value]
  ElMessage.success(`已全选当前筛选结果：${filtered.value.length} 条（跨页生效）`)
}

async function batchAssign() {
  if (!selected.value.length) return
  let owner = ''
  try {
    const r = await ElMessageBox.prompt(
      `将把选中的 ${selected.value.length} 条缺口分派给：`,
      '批量分派',
      { inputPlaceholder: '负责人，如：开发 / 张工', inputValidator: (v) => (v && v.trim().length >= 1) || '请填写负责人' },
    )
    owner = r.value.trim()
  } catch {
    return
  }
  selected.value.forEach((f) => (f.owner = owner))
  logAudit('批量分派缺口', `${selected.value.length} 条`, `负责人=${owner}`)
  notify('缺口已批量分派', 'success', `${selected.value.length} 条 → ${owner}`, '/findings')
  ElMessage.success(`已分派 ${selected.value.length} 条给「${owner}」`)
  selected.value = []
}

const statuses = ['待处理', '修复中', '待复验', '争议', '已关闭', '已豁免']
const form = reactive({ title: '', sev: 'P1', cap: '', expect: '' })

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

// 本地可写副本：确认后追加的记录能立刻出现在分页表格里（演示环境不落库）
const rows = ref(findings.map((f) => ({ ...f, ...splitEvidence(f.evidence) })))
const modules = computed(() => [...new Set(rows.value.map((f) => f.module))])

const legacyEvidence = computed(() => cur.value?.legacyEvidence || [])

// 证据上传的候选绑定：后端 candidate 表用候选 ID（如 C-ENG-101），
// 项目上存的是版本号（如 1.0.1），这里做一次解析，解析不到就留空（后端允许先到后绑）。
const currentCandidateId = computed(() => {
  const project = app.project
  if (!project) return ''
  const p = workspace.projects.find((x) => x.id === project)
  const version = p?.candidate
  const all = workspace.candidates.filter((c) => c.project === project)
  const hit =
    all.find((c) => c.status === '冻结' && version && c.version === version) ||
    all.find((c) => c.status === '冻结') ||
    all.find((c) => version && c.version === version) ||
    all[0]
  return hit?.id || ''
})

// 上传成功后写审计：缺口 ID + 权威 SHA256 前 12 位（服务端返回的，不是本地哈希）
function onEvidenceUploaded(item) {
  const target = cur.value?.id || item?.target || ''
  logAudit('上传证据', target, String(item?.sha256 || '').slice(0, 12))
}

const filtered = computed(() =>
  rows.value.filter((f) => {
    if (kw.value && !(f.title + f.id + f.cap).includes(kw.value)) return false
    if (sev.value && f.sev !== sev.value) return false
    if (status.value && f.status !== status.value) return false
    if (mod.value && f.module !== mod.value) return false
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
watch([kw, sev, status, mod], () => (page.value = 1))
watch(size, () => (page.value = 1))
watch(pageCount, (n) => {
  if (page.value > n) page.value = n
})

const p0Open = computed(
  () => rows.value.filter((f) => f.sev === 'P0' && !['已关闭', '已豁免'].includes(f.status)).length,
)

const drawerTitle = computed(() => {
  if (!cur.value) return ''
  return (app.showCodes ? cur.value.id + ' · ' : '') + cur.value.title
})

function statusType(s) {
  return s === '已关闭' ? 'success' : s === '已豁免' ? 'info' : s === '待复验' ? 'warning' : s === '争议' ? 'danger' : ''
}
function stepOf(s) {
  return { 待处理: 1, 修复中: 2, 待复验: 3, 争议: 3, 已关闭: 4, 已豁免: 4 }[s] ?? 0
}
function nextStatus(s) {
  return { 待处理: '修复中', 修复中: '待复验', 待复验: '已关闭', 争议: '待复验' }[s] || ''
}
function open(row) {
  cur.value = row
  drawer.value = true
}

function nowText() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}`
}

function openCreate() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能登记缺口')
  createDlg.value = true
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

async function submitCreate() {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能登记缺口')
  const title = form.title.trim()
  if (!title) return ElMessage.warning('请先填写缺口标题')
  // 没有证据的判定无效（标准 §9.3）：先校验证据，再走二次确认
  const check = validateEvidence(newEvidence.value)
  if (!check.ok) return ElMessage.warning(check.problems[0])
  const reason = await askReason(
    '登记缺口 · 二次确认',
    '登记缺口会写入账本并通知责任人。请填写登记理由（至少 4 个字），该理由将写入审计日志。',
    '确认登记',
    '例如：本轮体检发现导入无任何反馈，按标准 §2 登记为 P0 缺口',
  )
  if (!reason) return

  const nextNo = rows.value.reduce((m, f) => Math.max(m, Number(String(f.id).replace(/\D/g, '')) || 0), 0) + 1
  const id = 'F-' + String(nextNo).padStart(4, '0')
  rows.value.unshift({
    id,
    title,
    sev: form.sev,
    status: '待处理',
    module: '人工登记',
    source: '人工登记',
    cap: form.cap || '—',
    facts: title,
    expect: form.expect || '—',
    actual: '待复现',
    owner: '未分配',
    created: nowText(),
    fixVer: '—',
    evidence: [...newEvidence.value],
    legacyEvidence: [],
    rule: '人工登记',
  })
  page.value = 1
  createDlg.value = false
  form.title = ''
  form.cap = ''
  form.expect = ''
  newEvidence.value = []
  ElMessage.success(`已登记 ${id}`)
  notify(`${id} 已登记：${title}`, 'warning', reason, '/findings')
  logAudit('登记缺口', id, reason)
}

async function advanceStatus(row) {
  if (!canWrite.value) return ElMessage.warning('甲方只读，不能流转状态')
  const to = nextStatus(row.status)
  if (!to) return
  const from = row.status
  const reason = await askReason(
    '状态流转 · 二次确认',
    `确认将「${row.title}」从「${from}」流转为「${to}」？请填写理由（至少 4 个字），该理由将写入审计日志。`,
    '确认流转',
    '例如：开发已提交 1.0.1 修复证据，转待复验',
  )
  if (!reason) return
  row.status = to
  ElMessage.success(`状态已流转为「${to}」`)
  notify(`${row.id} 状态流转：${from} → ${to}`, 'info', reason, '/findings')
  logAudit('状态流转', row.id, `${from} → ${to}：${reason}`)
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
.ev-miss {
  color: var(--ah-danger);
  font-size: 12px;
}

/* ---------- 窄屏卡片列表（一条缺口一张卡，不平移表格） ---------- */
.m-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
}
.m-card {
  display: flex;
  align-items: center;
  gap: 8px;
  box-sizing: border-box;
  min-height: 56px;
  padding: 12px;
  background: #fff;
  border: 1px solid var(--ah-border);
  border-radius: 10px;
}
.m-card.m-sel {
  border-color: var(--ah-primary);
  background: var(--ah-primary-weak);
}
.m-ck {
  flex: 0 0 auto;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 28px;
  min-height: 44px;
}
.m-body {
  flex: 1 1 auto;
  min-width: 0;
  cursor: pointer;
}
.m-title {
  display: flex;
  flex-wrap: wrap;
  align-items: baseline;
  gap: 6px;
  line-height: 1.4;
}
.m-code {
  font-size: 12px;
  flex: 0 0 auto;
}
.m-text {
  font-size: 14px;
  font-weight: 600;
  color: var(--ah-text);
  overflow-wrap: anywhere;
}
.m-tags {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 6px;
  margin-top: 6px;
}
.m-src {
  font-size: 12px;
  color: var(--ah-text-3);
}
.m-sub {
  margin-top: 6px;
  font-size: 12px;
  line-height: 1.5;
  color: var(--ah-text-2);
  overflow-wrap: anywhere;
}
.m-dot {
  margin: 0 4px;
  color: var(--ah-text-3);
}
.m-view {
  flex: 0 0 auto;
  min-height: 36px;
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
</style>
