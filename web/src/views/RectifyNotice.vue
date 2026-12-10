<template>
  <div class="paper-stage">
    <div class="paper-toolbar no-print">
      <span class="hint">整改通知单 · 可打印 · 限期回复 · 编号与签章区齐全</span>
      <el-tag size="small" type="warning" effect="plain">演示数据，非真实验收结论</el-tag>
      <el-tag v-if="isClient" size="small" type="info" effect="plain">甲方只读：本页仅打印 / 导出</el-tag>
      <span class="spacer"></span>
      <el-button size="small" @click="print">打印 / 另存为 PDF</el-button>
      <el-button size="small" type="primary" :loading="exporting" @click="exportHtml">导出为 HTML</el-button>
    </div>

    <article id="rectify-notice-doc" class="print-doc paper notice-doc">
      <header class="doc-head">
        <div>
          <div class="doc-kicker">AcceptanceHub · 项目验收文书</div>
          <h1 class="doc-title">整改通知单</h1>
          <div class="doc-no mono">编号：{{ DOC_NO }}</div>
        </div>
        <div class="doc-stamp">演示数据<br />非真实验收结论</div>
      </header>

      <section class="doc-meta-grid">
        <div><span>被通知方</span><b>开发方（{{ project.name }} 项目组）</b></div>
        <div><span>发出方</span><b>甲方 / 验收方（AcceptanceHub）</b></div>
        <div><span>项目名称</span><b>{{ project.name }}</b></div>
        <div><span>项目编号</span><b class="mono">{{ project.id }}</b></div>
        <div><span>候选版本</span><b class="mono">{{ project.candidate }}</b></div>
        <div><span>发出日期</span><b class="mono">2026-12-08</b></div>
      </section>

      <section class="doc-section">
        <h2>一、整改事项（{{ rows.length }} 项）</h2>
        <table class="doc-table">
          <thead>
            <tr>
              <th style="width: 6%">序号</th>
              <th style="width: 11%">缺口编号</th>
              <th>问题描述</th>
              <th style="width: 8%">严重度</th>
              <th style="width: 16%">要求完成时间</th>
              <th style="width: 20%">依据</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="(row, index) in rows" :key="row.id">
              <td class="ta-c mono">{{ index + 1 }}</td>
              <td class="mono">{{ row.id }}</td>
              <td>
                <b>{{ row.title }}</b>
                <div class="doc-sub">{{ row.facts }}</div>
                <div class="doc-sub">{{ row.module }} · 当前状态：{{ row.status }} · 关联 {{ row.cap }}</div>
              </td>
              <td><span :class="['doc-verdict', row.sev === 'P0' ? 'bad' : row.sev === 'P1' ? 'warn' : 'info']">{{ row.sev }}</span></td>
              <td class="mono">{{ row.due }}<div class="doc-sub">（{{ row.workdays }} 个工作日）</div></td>
              <td class="doc-sub">{{ row.rule }}</td>
            </tr>
          </tbody>
        </table>
        <div class="doc-sub" style="margin-top: 6px">
          数据口径：缺口账本中状态不为「已关闭」「已豁免」的全部记录；按严重度排序，P0/P1 优先。
        </div>
      </section>

      <section class="doc-section">
        <h2>二、整改要求</h2>
        <ol class="doc-list">
          <li>对表中每一项提交可复核修复证据（截图 / 响应 / 日志 + SHA256），并在缺口账本中更新为「待复验」；仅口头说明或仅提交代码不算闭环。</li>
          <li>P0 项须在 3 个工作日内闭环；无法按期完成的，须提交书面说明与新的完成时间，经甲方书面同意后方可顺延。</li>
          <li>修复后重新构建的候选版本必须更新版本号与候选 SHA；旧证据标记 superseded，禁止用旧 SHA 冒充当前版本。</li>
          <li>复验必须换候选版本、用同一判据重跑；未复验的「已修复」不得计入通过。</li>
          <li>涉及交付物形态缺失的，须补齐五形态并附 SHA256SUMS；缺一即 GATE-04 不达标。</li>
        </ol>
      </section>

      <section class="doc-section">
        <h2>三、回复期限</h2>
        <div class="doc-note">
          自本通知发出之日起 <b>3 个工作日</b>内（即 <b class="mono">{{ replyDeadline }} 18:00</b> 前）书面回复整改计划、责任人与预计完成时间。
          P0 项须同步提交闭环证据；其余项最迟按表中「要求完成时间」完成。
        </div>
      </section>

      <section class="doc-section">
        <h2>四、逾期后果</h2>
        <div class="doc-note">
          逾期未回复或未完成整改的，甲方有权：① 暂停验收 / 试用；② 按合同约定扣减相应款项或延后付款；
          ③ 将缺口升级为阻断项并记入验收报告；④ 不签发验收单，由此产生的延期责任由开发方承担。
        </div>
      </section>

      <section class="doc-section">
        <h2>五、签章</h2>
        <div class="doc-sign">
          <div class="sign-cell">
            <div class="sign-role">发出方（签字/盖章）</div>
            <div class="sign-line"></div>
            <div class="sign-date">日期：____年__月__日</div>
          </div>
          <div class="sign-cell">
            <div class="sign-role">接收方（签字/盖章）</div>
            <div class="sign-line"></div>
            <div class="sign-date">日期：____年__月__日</div>
          </div>
        </div>
      </section>

      <p class="doc-declaration">本整改通知单为项目内部确认文件，不构成《中华人民共和国电子签名法》意义上的可靠电子签名。</p>

      <footer class="doc-foot">
        <span>演示数据，非真实验收结论 · AcceptanceHub</span>
        <span>整改通知单 {{ DOC_NO }}</span>
      </footer>
    </article>

    <!-- 整改回复：被通知方逐条填写 + 附证据；不在打印件内（文书版式不变） -->
    <section class="card reply-card no-print">
      <div class="card-h">
        <b>整改回复（被通知方填写）</b>
        <span class="sub">逐条填写回复说明并附证据；两项缺一不可提交</span>
        <span class="right">
          <el-tag size="small" type="success" effect="plain">{{ submittedCount }} / {{ rows.length }} 条已回复</el-tag>
        </span>
      </div>

      <div v-if="receipt" class="reply-receipt" role="status">
        <el-icon :size="16"><CircleCheckFilled /></el-icon>
        <span>
          已于 <b class="mono">{{ receipt.at }}</b> 提交整改回复：{{ receipt.count }} 条，附证据 {{ receipt.evidence }} 个，状态「待复验」。
          验收方复核入口 → <router-link to="/findings" class="mono">/findings</router-link>
        </span>
      </div>

      <div v-if="isClient" class="reply-lock">
        <el-icon><InfoFilled /></el-icon>
        <span>整改回复由被通知方（开发/供应商）提交；当前为甲方（验收方）只读视图，不能填写、不能提交，复核请在「缺口账本」内完成。</span>
      </div>

      <div class="reply-list">
        <div v-for="(row, i) in rows" :key="'reply-' + row.id" class="reply-item">
          <div class="reply-head">
            <span class="mono reply-id">{{ row.id }}</span>
            <span class="reply-title">{{ row.title }}</span>
            <span class="reply-sub hint">第 {{ i + 1 }} / {{ rows.length }} 条 · {{ row.sev }} · 要求 {{ row.due }} 前完成</span>
            <span class="spacer"></span>
            <el-tag size="small" :type="row.state === 'submitted' ? 'success' : 'info'" effect="plain">
              {{ row.state === 'submitted' ? '已回复待复验' : '待回复' }}
            </el-tag>
          </div>
          <div class="reply-body">
            <div class="reply-col">
              <div class="reply-label hint">回复说明（必填，≥10 字）</div>
              <el-input
                v-model="row.reply"
                type="textarea"
                :rows="3"
                :readonly="!canWrite"
                :disabled="!canWrite"
                maxlength="500"
                show-word-limit
                :placeholder="canWrite ? '写清：改了什么 · 改在哪 · 如何复核；只写「已修复」不算' : '只读：整改回复由被通知方（开发/供应商）提交'"
              />
            </div>
            <div class="reply-col">
              <div class="reply-label hint">证据（至少 1 个，自动算 SHA256）</div>
              <EvidenceUpload v-model="row.evidence" :readonly="!canWrite" />
            </div>
          </div>
        </div>
      </div>

      <div class="reply-foot">
        <span class="hint">
          <template v-if="isClient">整改回复由被通知方（开发/供应商）提交；甲方复核在「缺口账本」进行。</template>
          <template v-else>提交后逐条转为「待复验」，由验收方复核；仅填写不提交不改变状态。</template>
          <template v-if="draft.at"> · 上次保存草稿 <b class="mono">{{ draft.at }}</b>（草稿仅保存在本次会话）</template>
        </span>
        <span class="spacer"></span>
        <el-button size="small" :disabled="!canWrite" @click="saveDraft">保存草稿</el-button>
        <el-button size="small" type="primary" :disabled="!canWrite" :loading="submitting" @click="submitReply">提交整改回复</el-button>
      </div>
    </section>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import EvidenceUpload from '@/components/EvidenceUpload.vue'
import { findings, projects } from '@/data/mock'
import { app, canWrite, isClient, notify, logAudit } from '@/stores/app'
import { validateEvidence } from '@/utils/file-hash'
import { download } from '@/utils/zip'
import { ensurePaperStyles, standaloneHtml } from '@/utils/export-package'

const props = defineProps({
  project: { type: String, default: 'ENG' },
})

const DOC_NO = 'AH-RCT-20261208-01'
const exporting = ref(false)

onMounted(ensurePaperStyles)

const project = computed(
  () =>
    projects.find((p) => p.id === props.project) ||
    projects.find((p) => p.id === app.project) ||
    projects[0],
)

const BASE_DATE = new Date(2026, 11, 8)

function addWorkdays(base, days) {
  const d = new Date(base.getFullYear(), base.getMonth(), base.getDate())
  let added = 0
  while (added < days) {
    d.setDate(d.getDate() + 1)
    const weekday = d.getDay()
    if (weekday !== 0 && weekday !== 6) added += 1
  }
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`
}

const DUE = {
  P0: { date: addWorkdays(BASE_DATE, 3), days: 3 },
  P1: { date: addWorkdays(BASE_DATE, 5), days: 5 },
  P2: { date: addWorkdays(BASE_DATE, 8), days: 8 },
  P3: { date: addWorkdays(BASE_DATE, 10), days: 10 },
}

const replyDeadline = DUE.P0.date

const SEVERITY_RANK = { P0: 0, P1: 1, P2: 2, P3: 3 }

// 文书表格与回复区共用同一份数据：缺口账本中未闭环的记录，一次排序、一份数组。
// 每行除文书字段外，附回复区状态：reply（回复说明）/ evidence（证据数组）/ state（pending|submitted）。
const rows = reactive(
  findings
    .filter((f) => f.status !== '已关闭' && f.status !== '已豁免')
    .slice()
    .sort((a, b) => (SEVERITY_RANK[a.sev] ?? 9) - (SEVERITY_RANK[b.sev] ?? 9) || a.id.localeCompare(b.id))
    .map((f) => ({
      id: f.id,
      title: f.title,
      facts: f.facts,
      module: f.module,
      status: f.status,
      cap: f.cap,
      sev: f.sev,
      rule: f.rule,
      due: DUE[f.sev]?.date || '—',
      workdays: DUE[f.sev]?.days || '—',
      reply: '',
      evidence: [],
      state: 'pending',
    })),
)

const REPLY_MIN = 10
const submitting = ref(false)
// 回执摘要（仅本次会话，不落库）
const receipt = ref(null)
// 草稿快照：只记录「上次保存」的时间与条数，内容本身就在 rows 这个 reactive 里
const draft = reactive({ at: '', filled: 0 })

const submittedCount = computed(() => rows.filter((r) => r.state === 'submitted').length)

function nowText() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

/** 逐条校验：①回复说明 ≥10 字 ②至少 1 个合格证据。返回全部待补项。 */
function collectProblems() {
  const problems = []
  rows.forEach((row, i) => {
    const n = i + 1
    const text = String(row.reply || '').trim()
    if (text.length < REPLY_MIN) {
      problems.push(`第 ${n} 条 ${row.id} 回复说明不足 ${REPLY_MIN} 字（当前 ${text.length} 字）`)
    }
    const v = validateEvidence(row.evidence)
    if (!v.ok) problems.push(`第 ${n} 条 ${row.id} ${v.problems[0]}`)
  })
  return problems
}

function saveDraft() {
  if (!canWrite.value) {
    ElMessage.warning('整改回复由被通知方（开发/供应商）提交，当前角色只读')
    return
  }
  draft.filled = rows.filter((r) => String(r.reply || '').trim() || r.evidence.length).length
  draft.at = nowText()
  ElMessage.info(`草稿已保存（${draft.filled} / ${rows.length} 条有内容）。草稿仅保存在本次会话，刷新或离开页面即丢失。`)
}

async function submitReply() {
  if (!canWrite.value) {
    ElMessage.warning('整改回复由被通知方（开发/供应商）提交，当前角色只读')
    return
  }
  const problems = collectProblems()
  if (problems.length) {
    const shown = problems.slice(0, 3).join('；')
    ElMessage.warning({
      message: `${shown}${problems.length > 3 ? `；…共 ${problems.length} 处待补` : ''}`,
      duration: 6000,
      showClose: true,
    })
    return
  }

  submitting.value = true
  try {
    await ElMessageBox.confirm('提交后将转为「待复验」，由验收方复核。', '提交整改回复', {
      type: 'warning',
      confirmButtonText: '确认提交',
      cancelButtonText: '再检查一下',
    })
  } catch {
    submitting.value = false
    return
  }

  const at = nowText()
  const count = rows.length
  const evidenceCount = rows.reduce((sum, r) => sum + (r.evidence?.length || 0), 0)
  rows.forEach((r) => {
    r.state = 'submitted'
  })
  receipt.value = { at, count, evidence: evidenceCount }
  draft.at = ''

  logAudit('提交整改回复', DOC_NO, `${count} 条，附证据 ${evidenceCount} 个`)
  notify('整改回复已提交', 'success', `${count} 条转待复验，等待验收方复核`, '/findings')
  ElMessage.success(`已提交 ${count} 条整改回复，状态转为「待复验」`)
  submitting.value = false
}

function print() {
  window.print()
}

function exportHtml() {
  exporting.value = true
  try {
    const node = document.getElementById('rectify-notice-doc')
    if (!node) throw new Error('未找到整改通知单内容')
    const html = standaloneHtml({
      title: `整改通知单 ${DOC_NO}`,
      body: node.outerHTML,
    })
    const filename = `整改通知单_${DOC_NO}.html`
    download(new Blob([html], { type: 'text/html;charset=utf-8' }), filename)
    notify('整改通知单已导出', 'success', filename, '/rectify-notice')
    logAudit('导出整改通知单', filename, '可打印 HTML（内部确认文件）')
  } catch (err) {
    console.error('[exportRectifyNotice]', err)
    ElMessage.error('导出失败：' + (err?.message || err))
  } finally {
    exporting.value = false
  }
}
</script>

<style scoped>
/* 回复区：文书之外的独立工作面板；打印时由 .no-print 隐藏，文书版式不受影响 */
.reply-card {
  max-width: 1180px;
  margin: 16px auto 0;
}
.reply-receipt {
  display: flex;
  align-items: flex-start;
  gap: 8px;
  margin-bottom: 12px;
  padding: 10px 12px;
  background: #f0fdf4;
  border: 1px solid #bbf7d0;
  border-radius: 8px;
  color: #15803d;
  font-size: 12.5px;
  line-height: 1.7;
}
.reply-receipt .el-icon {
  margin-top: 2px;
  flex: 0 0 auto;
}
.reply-lock {
  display: flex;
  align-items: flex-start;
  gap: 8px;
  margin-bottom: 12px;
  padding: 9px 12px;
  background: #f8fafc;
  border: 1px dashed #cbd5e1;
  border-radius: 8px;
  color: #475569;
  font-size: 12.5px;
  line-height: 1.7;
}
.reply-list {
  display: flex;
  flex-direction: column;
  gap: 10px;
}
.reply-item {
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 10px 12px;
  background: #fff;
}
.reply-head {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
}
.reply-id {
  color: #1d4ed8;
  background: var(--ah-primary-weak);
  border: 1px solid #c7d7fe;
  border-radius: 4px;
  padding: 1px 6px;
}
.reply-title {
  font-size: 13px;
  font-weight: 600;
}
.reply-sub {
  flex: 0 0 auto;
}
.reply-body {
  display: grid;
  grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);
  gap: 12px;
  margin-top: 8px;
}
.reply-label {
  margin-bottom: 4px;
  font-size: 11.5px;
}
.reply-foot {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-top: 12px;
  padding-top: 10px;
  border-top: 1px dashed var(--ah-border);
}
@media (max-width: 1100px) {
  .reply-body {
    grid-template-columns: minmax(0, 1fr);
  }
}
</style>
