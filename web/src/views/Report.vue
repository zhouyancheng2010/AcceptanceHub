<template>
  <div class="report-page">
    <div class="row no-print" style="margin-bottom: 12px; flex-wrap: wrap">
      <span class="hint">给验收方看的一页纸：结论 · 红线 · 变化 · 决策项 · 抽样 · 未验证项</span>
      <el-tag size="small" type="warning" effect="plain">演示数据，非真实验收结论</el-tag>
      <el-tag v-if="isClient" size="small" type="info" effect="plain">甲方只读：本页仅打印 / 导出</el-tag>
      <span class="spacer"></span>
      <el-button size="small" @click="print">打印 / 另存为 PDF</el-button>
      <el-button size="small" type="primary" :loading="exporting" @click="exportPackage">
        导出验收包（zip）
      </el-button>
      <el-button size="small" :loading="batchExporting" :disabled="!candidateList.length" @click="openBatch">
        批量导出（多候选对比）
      </el-button>
    </div>

    <div id="report-doc" class="report print-doc">
      <div class="doc-head">
        <div>
          <div class="doc-kicker">AcceptanceHub · 一页纸验收报告</div>
          <h1>验收报告 · {{ project.name }}</h1>
          <div class="doc-no mono">报告编号：{{ REPORT_NO }} · 项目：{{ project.name }}</div>
        </div>
        <div class="doc-demo">演示数据<br />非真实验收结论</div>
      </div>

      <div class="meta">
        候选版本 {{ project.candidate }} · SHA a91f4c2e…7b9d · 标准绑定 bf31…9a2c · 证据包 4e81…c03d<br />
        生成时间 2026-12-08 15:40 · 模式：单人模式（豁免未经第二人确认）
      </div>

      <div class="verdict bad">
        结论：不可放行 —— 阻断性 P0 缺口 1 条未闭环（F-0004 消息中心），证据完整率 89% &lt; 95%
      </div>
      <div class="hint" style="margin-top: 6px">
        口径：阻断性 P0 指影响核心流程、必须闭环后才能交付的 P0。缺口账本全量未闭环 P0 共
        <b>{{ p0Open.length }}</b> 条（含待复验），详见「缺口清单.csv」与整改通知单。
      </div>

      <h2>① 本次检查覆盖（报告永不空白）</h2>
      <table>
        <tr><th>项</th><th>数值</th><th>说明</th></tr>
        <tr><td>已检查</td><td>20 项</td><td>自动 8 · 任务 9 · 人工 3（基线检查集）</td></tr>
        <tr><td>覆盖域</td><td>9 / 12</td><td>未覆盖：搜索 · 批量 · 定时</td></tr>
        <tr><td>未闭环缺口</td><td>{{ openFindings.length }} 条</td><td>P0 {{ p0Open.length }}（含待复验）· P1 {{ p1Open.length }} · P2 {{ p2Open.length }}</td></tr>
        <tr><td>证据完整率</td><td>89%</td><td>门限 ≥95%；缺证据项不得按通过计</td></tr>
        <tr><td>交付物</td><td>{{ acceptedDeliverables }} / {{ deliverables.length }} 已接收</td><td>五形态齐套 3 / 5；GATE-04 未达标</td></tr>
      </table>

      <h2>② 红线</h2>
      <table>
        <tr><th>项</th><th>当前</th><th>门限</th><th>判定</th></tr>
        <tr><td>P0 阻断未闭环</td><td>1（F-0004 消息中心）</td><td>0</td><td>不通过</td></tr>
        <tr><td>P0 全部未闭环</td><td>{{ p0Open.length }}（含待复验）</td><td>0</td><td>不通过</td></tr>
        <tr><td>证据完整率</td><td>89%</td><td>≥95%</td><td>不通过</td></tr>
        <tr><td>STALE 证据</td><td>0</td><td>0</td><td>通过</td></tr>
        <tr><td>豁免到期</td><td>1（W-0001，23 天）</td><td>0</td><td>关注</td></tr>
        <tr><td>交付物齐套</td><td>3/5 形态</td><td>5/5</td><td>不通过</td></tr>
      </table>

      <h2>③ 变化（对比 1.0.0）</h2>
      <table>
        <tr><th>类型</th><th>内容</th></tr>
        <tr><td>已修复</td><td>F-0001 忘记密码 · F-0002 背词下一组 · F-0003 不遮罩模式</td></tr>
        <tr><td>新增风险</td><td>F-0004 消息中心（P0）· F-0009 删除无撤销（P1）</td></tr>
        <tr><td>证据作废</td><td>旧候选 C-ENG-100 的 12 条证据已标记 superseded</td></tr>
      </table>

      <h2>④ 需要你决策（3 件）</h2>
      <table>
        <tr><th>#</th><th>事项</th><th>选项</th></tr>
        <tr><td>1</td><td>F-0004 消息中心</td><td>本次补（约 1.5–2 天）／ 列为范围外并双签</td></tr>
        <tr><td>2</td><td>GATE-03 证据完整率 89%</td><td>补 4 条证据 ／ 降门限（需记录理由）</td></tr>
        <tr><td>3</td><td>W-0001 中文路径</td><td>接受豁免（12-31 复审）／ 改为自动选英文目录</td></tr>
      </table>

      <h2>⑤ 抽样（他不可能看 2000 条）</h2>
      <table>
        <tr><th>级别</th><th>比例</th><th>抽样数</th><th>结论</th></tr>
        <tr><td>P0</td><td>100%</td><td>3 / 3</td><td>1 条未闭环</td></tr>
        <tr><td>P1</td><td>30%</td><td>4 / 12</td><td>未发现新问题</td></tr>
        <tr><td>P2</td><td>10%</td><td>1 / 8</td><td>未发现新问题</td></tr>
      </table>
      <div style="margin-top: 8px; font-size: 12px; color: #6b7280">
        抽样种子 20261207（可复算）。抽 8 条未发现问题时，残余缺陷率 ≤ 37.5%（95% 置信上限 3/N）。
      </div>

      <h2>⑥ 未验证项（不得按通过计）</h2>
      <table>
        <tr><th>项</th><th>状态</th><th>说明</th></tr>
        <tr><td>T-06 上传超限</td><td>未执行</td><td>无执行记录，不能计入覆盖率</td></tr>
        <tr><td>T-11 监听进程告警</td><td>未执行</td><td>无执行记录，F-0005 仍为修复中</td></tr>
        <tr><td>CAP-AUTH-004 会话超时</td><td>仅声明（L1）</td><td>只有代码声明，无超时响应证据</td></tr>
        <tr><td>CAP-OPS-021 备份恢复</td><td>无演练记录（L1）</td><td>有备份脚本，未做恢复演练</td></tr>
        <tr><td>BSL-017 运行探测</td><td>派单未回填</td><td>报告按「未验证」标注，不按通过处理</td></tr>
      </table>
      <div class="hint" style="margin-top: 6px">
        未验证项不计入「通过」，也不用于冲抵 P0；复验必须换候选版本并附可复核证据。
      </div>

      <h2>⑦ 签字声明</h2>
      <div style="font-size: 12.5px; line-height: 1.9">
        本人已审阅该证据包（哈希 4e81…c03d），就其中列明事项作出如下结论。<br />
        系统提供证据与缺口清单，<b>不替代专业判断</b>。
      </div>
      <div class="signature-statement">
        本签字为项目内部确认，不构成《中华人民共和国电子签名法》意义上的可靠电子签名，不对第三方产生法律约束力；<br />
        对外交付效力以另行签署的合同为准。因「不可放行」导致的延期，责任由签字人自行承担。
      </div>

      <div class="sign-grid">
        <div>
          <div class="sign-role">甲方（签字/盖章）</div>
          <div class="sign-line"></div>
          <div class="sign-date">日期：____年__月__日</div>
        </div>
        <div>
          <div class="sign-role">乙方（签字/盖章）</div>
          <div class="sign-line"></div>
          <div class="sign-date">日期：____年__月__日</div>
        </div>
        <div>
          <div class="sign-role">日期</div>
          <div class="sign-line"></div>
          <div class="sign-date mono">2026-12-08</div>
        </div>
      </div>

      <div class="doc-foot">
        <span>演示数据，非真实验收结论 · AcceptanceHub</span>
        <span>第 1 页 · 内容若跨页以打印预览为准</span>
      </div>
    </div>

    <el-dialog
      v-model="batchDlg"
      title="批量导出（多候选对比）"
      width="900px"
      append-to-body
      :close-on-click-modal="false"
    >
      <div class="hint" style="margin-bottom: 10px">
        勾选要纳入对比的候选版本（默认全选）。导出包内每个候选一份
        <span class="mono">report-&lt;版本&gt;.html</span>，外加 <span class="mono">对比.csv</span>（行 = 候选版本）。
      </div>

      <div class="row" style="margin-bottom: 8px">
        <el-checkbox :model-value="allSelected" :indeterminate="someSelected" @change="toggleAll">全选</el-checkbox>
        <span class="spacer"></span>
        <span class="hint">已选 <b>{{ selected.length }}</b> / {{ candidateRows.length }} 个候选</span>
      </div>

      <el-table :data="candidateRows" size="small" max-height="340" empty-text="没有候选版本：先到「项目与候选」登记">
        <el-table-column width="46" align="center">
          <template #header>
            <el-checkbox :model-value="allSelected" :indeterminate="someSelected" @change="toggleAll" />
          </template>
          <template #default="{ row }">
            <el-checkbox :model-value="selected.includes(row.id)" @change="toggleOne(row.id)" />
          </template>
        </el-table-column>
        <el-table-column label="候选 / 版本" min-width="168">
          <template #default="{ row }">
            <div><span class="mono">{{ row.id }}</span> · 版本 {{ row.version }}</div>
            <div class="hint">{{ projectName(row.project) }}</div>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="88" align="center">
          <template #default="{ row }">
            <el-tag size="small" :type="row.status === '冻结' ? 'success' : row.status === '被取代' ? 'warning' : 'info'" effect="plain">
              {{ row.status }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="P0" width="58" align="center">
          <template #default="{ row }">{{ row.m.p0Text }}</template>
        </el-table-column>
        <el-table-column label="证据完整率" width="110" align="center">
          <template #default="{ row }">{{ row.m.evidenceText }}</template>
        </el-table-column>
        <el-table-column label="交付物齐套" width="100" align="center">
          <template #default="{ row }">{{ row.m.deliverText }}</template>
        </el-table-column>
        <el-table-column label="门禁结论" min-width="220">
          <template #default="{ row }">
            <span :style="{ color: row.m.releasable ? '#15803d' : '#b91c1c' }">{{ row.m.gateText }}</span>
          </template>
        </el-table-column>
      </el-table>

      <div class="hint" style="margin-top: 8px">
        全部为演示数据：P0 取缺口账本中该候选仍未闭环的 P0；被取代候选的证据已标记 superseded，不参与本次对比结论。
      </div>

      <template #footer>
        <el-button size="small" @click="batchDlg = false">取消</el-button>
        <el-button size="small" type="primary" :loading="batchExporting" @click="exportBatch">
          导出 {{ selected.length }} 个候选
        </el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { app, isClient, notify, logAudit } from '@/stores/app'
import { session } from '@/auth/session'
import { findings, deliverables, kpi, projects } from '@/data/mock'
import { exportAcceptancePackage } from '@/utils/export-package'
import { makeZip, download } from '@/utils/zip'
import { workspace } from '@/stores/workspace'
import { prefs } from '@/stores/prefs'

const props = defineProps({
  project: { type: String, default: 'ENG' },
})

const REPORT_NO = 'AH-RPT-20261208-01'
const exporting = ref(false)

const project = computed(
  () =>
    projects.find((p) => p.id === props.project) ||
    projects.find((p) => p.id === app.project) ||
    projects[0],
)

const openFindings = computed(() => findings.filter((f) => f.status !== '已关闭' && f.status !== '已豁免'))
const p0Open = computed(() => openFindings.value.filter((f) => f.sev === 'P0'))
const p1Open = computed(() => openFindings.value.filter((f) => f.sev === 'P1'))
const p2Open = computed(() => openFindings.value.filter((f) => f.sev === 'P2'))
const acceptedDeliverables = computed(() => deliverables.filter((d) => d.status === '已接收').length)

// ================= 批量导出（多候选对比） =================
// 只做导出：不改 export-package.js，每个候选内联生成一份简化版 report-<版本>.html。
const CLOSED_STATUS = ['已关闭', '已豁免']
const DEMO_NOTE = '演示数据，非真实验收结论'

const batchDlg = ref(false)
const batchExporting = ref(false)
const selected = ref([])

const candidateList = computed(() => workspace.candidates)
const projectName = (id) => projects.find((p) => p.id === id)?.name || id
const allSelected = computed(
  () => candidateList.value.length > 0 && selected.value.length === candidateList.value.length,
)
const someSelected = computed(
  () => selected.value.length > 0 && selected.value.length < candidateList.value.length,
)

const pad2 = (n) => String(n).padStart(2, '0')
const pct = (v) => `${Math.round(Number(v) * 1000) / 10}%`
const shortSha = (s) => {
  const t = String(s || '')
  return t.length > 16 ? `${t.slice(0, 8)}…${t.slice(-4)}` : t
}
function stamp(d = new Date()) {
  return `${d.getFullYear()}${pad2(d.getMonth() + 1)}${pad2(d.getDate())}-${pad2(d.getHours())}${pad2(d.getMinutes())}`
}
function humanTime(d = new Date()) {
  return `${d.getFullYear()}-${pad2(d.getMonth() + 1)}-${pad2(d.getDate())} ${pad2(d.getHours())}:${pad2(d.getMinutes())}`
}
function esc(v) {
  return String(v ?? '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;')
}
function csvCell(v) {
  const s = String(v ?? '')
  return /[",\r\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s
}

/**
 * 单个候选的对比指标，全部从既有演示数据推导：
 * - P0：该候选仍未闭环的 P0（含待复验；修复落在更新版本的仍算未闭环）；
 * - 证据完整率：当前冻结候选取项目 KPI；被取代候选的证据已 superseded，记「已作废」；
 * - 交付物：项目级「已接收 / 总数」；
 * - 未取证的候选（草稿 / 无检查集）只标「未体检」，不给放行结论。
 */
function candidateMetrics(c) {
  const gatePct = Number(prefs.evidenceRate) || 95
  const gate = gatePct / 100
  const scoped = c.project === project.value.id ? findings : []
  const examined = scoped.length > 0 && c.status !== '草稿'
  const p0 = examined
    ? scoped.filter((f) => f.sev === 'P0' && !CLOSED_STATUS.includes(f.status)).length
    : null
  const evidenceRate = examined && c.status === '冻结' ? Number(kpi.evidenceRate) : null
  const deliverDone = examined ? acceptedDeliverables.value : null
  const deliverTotal = examined ? deliverables.length : null
  const deliverOk = examined && deliverDone === deliverTotal

  const p0Text = examined ? String(p0) : '—'
  const evidenceText =
    evidenceRate != null ? pct(evidenceRate) : c.status === '被取代' ? '—（已作废）' : '—'
  const deliverText = examined ? `${deliverDone}/${deliverTotal}` : '—'

  const reasons = []
  if (examined) {
    if (p0 > 0) reasons.push(`P0 未清零 ${p0} 条`)
    if (evidenceRate == null) reasons.push(c.status === '被取代' ? '证据已作废，需重新取证' : '无证据完整率')
    else if (evidenceRate < gate) reasons.push(`证据完整率 ${pct(evidenceRate)} < ${gatePct}%`)
    if (!deliverOk) reasons.push(`交付物 ${deliverDone}/${deliverTotal}`)
  }
  const releasable = examined && p0 === 0 && evidenceRate != null && evidenceRate >= gate && deliverOk
  const gateText = !examined
    ? '未体检，不构成验收结论'
    : releasable
      ? '可放行'
      : `不可放行（${reasons.join('、')}）`

  return {
    examined, p0, p0Text, evidenceRate, evidenceText,
    deliverDone, deliverTotal, deliverOk, deliverText, releasable, gateText,
  }
}

const candidateRows = computed(() => candidateList.value.map((c) => ({ ...c, m: candidateMetrics(c) })))

function toggleAll(val) {
  selected.value = val ? candidateList.value.map((c) => c.id) : []
}
function toggleOne(id) {
  const i = selected.value.indexOf(id)
  if (i >= 0) selected.value.splice(i, 1)
  else selected.value.push(id)
}
function openBatch() {
  selected.value = candidateList.value.map((c) => c.id)
  batchDlg.value = true
}

function buildCompareCsv(rows) {
  const table = [['版本', 'P0数', '证据完整率', '交付物齐套', '门禁结论']]
  for (const c of rows) {
    const m = c.m || candidateMetrics(c)
    table.push([c.version, m.p0Text, m.evidenceText, m.deliverText, m.gateText])
  }
  return '\ufeff' + table.map((r) => r.map(csvCell).join(',')).join('\r\n') + '\r\n'
}

/** 简化版单候选报告（独立可打印 HTML）：标题 / 候选版本 / 结论 / 关键指标表格 + 演示数据标注 */
function candidateHtml(c, m, now) {
  const rows = [
    ['候选版本', `${c.version}（${c.id}）`],
    ['候选状态', c.status],
    ['候选 SHA256', shortSha(c.sha)],
    ['构建时间', c.builtAt || '—'],
    ['构建环境', c.env || '—'],
    ['P0 未闭环', m.p0Text],
    ['未闭环缺口', m.examined ? `${openFindings.value.length} 条（P0 ${p0Open.value.length}）` : '—'],
    ['证据完整率', m.evidenceText],
    ['交付物齐套', m.deliverText],
    ['门禁结论', m.gateText],
  ]
  const trs = rows.map(([k, v]) => `<tr><th>${esc(k)}</th><td>${esc(v)}</td></tr>`).join('\n    ')
  return `<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>验收报告 ${esc(c.version)} · ${esc(projectName(c.project))}</title>
<style>
  body { margin: 0; padding: 32px 24px; background: #eef1f6; color: #111827; font-family: "Microsoft YaHei", "PingFang SC", Arial, sans-serif; font-size: 13px; line-height: 1.7; }
  .doc { max-width: 820px; margin: 0 auto; background: #fff; padding: 34px 40px 28px; border: 1px solid #e5e7eb; box-shadow: 0 10px 30px rgba(15, 23, 42, .08); }
  .kicker { color: #6b7280; font-size: 11px; letter-spacing: .5px; }
  h1 { font-size: 25px; margin: 5px 0 6px; }
  .meta { color: #4b5563; font-size: 12px; margin-bottom: 14px; }
  .stamp { display: inline-block; border: 1px dashed #d97706; color: #b45309; background: #fffbeb; padding: 6px 10px; font-size: 11.5px; margin-bottom: 16px; }
  .verdict { border: 1px solid #fecaca; background: #fef2f2; color: #991b1b; padding: 10px 12px; border-radius: 4px; font-size: 13.5px; font-weight: 600; margin-bottom: 18px; }
  .verdict.ok { border-color: #bbf7d0; background: #f0fdf4; color: #15803d; }
  table { width: 100%; border-collapse: collapse; font-size: 12.5px; }
  th, td { border: 1px solid #d1d5db; padding: 6px 9px; text-align: left; vertical-align: top; }
  th { background: #f3f4f6; width: 30%; font-weight: 600; }
  .mono { font-family: Consolas, "Courier New", monospace; }
  .note { margin-top: 16px; padding-top: 10px; border-top: 1px solid #e5e7eb; color: #6b7280; font-size: 11.5px; line-height: 1.8; }
</style>
</head>
<body>
<article class="doc">
  <div class="kicker">AcceptanceHub · 一页纸验收报告（批量导出 · 多候选对比）</div>
  <h1>验收报告 · ${esc(projectName(c.project))}</h1>
  <div class="meta">
    候选版本 <b class="mono">${esc(c.version)}</b> · ${esc(c.id)} · 生成时间 <span class="mono">${esc(now)}</span> · 出具人 ${esc(session.user?.name || '验收方')}
  </div>
  <div class="stamp">${esc(DEMO_NOTE)}</div>
  <div class="verdict ${m.releasable ? 'ok' : ''}">结论：${m.releasable ? '可以放行' : '不可放行'} —— ${esc(m.gateText)}</div>
  <table>
    ${trs}
  </table>
  <div class="note">
    门槛（取自「设置 → 门槛与阈值」）：证据完整率 ≥ ${esc(prefs.evidenceRate)}% · 豁免到期预警 ≤ ${esc(prefs.waiverWarnDays)} 天 · P0 上限 ${esc(prefs.p0Cap)} 条（超出只提示，不强制降级）。<br>
    本报告由演示数据生成，仅用于功能演示；真实验收结论以签字快照与证据包哈希为准。
  </div>
</article>
</body>
</html>`
}

function uniqueFileName(base, used) {
  if (!used.has(base)) {
    used.add(base)
    return base
  }
  const i = base.lastIndexOf('.')
  const stem = i > 0 ? base.slice(0, i) : base
  const ext = i > 0 ? base.slice(i) : ''
  let n = 2
  while (used.has(`${stem}-${n}${ext}`)) n += 1
  const name = `${stem}-${n}${ext}`
  used.add(name)
  return name
}

async function exportBatch() {
  const rows = candidateRows.value.filter((c) => selected.value.includes(c.id))
  if (!rows.length) {
    ElMessage.warning('至少选择一个候选版本')
    return
  }
  batchExporting.value = true
  try {
    const now = new Date()
    const used = new Set()
    const files = rows.map((c) => {
      const ver = String(c.version || '').replace(/[\\/:*?"<>|\s]+/g, '-') || c.id
      return {
        name: uniqueFileName(`report-${ver}.html`, used),
        data: candidateHtml(c, c.m, humanTime(now)),
      }
    })
    files.push({ name: '对比.csv', data: buildCompareCsv(rows) })

    const filename = `多候选对比_${stamp(now)}.zip`
    download(makeZip(files, now), filename)

    logAudit('批量导出报告', `${rows.length} 个候选`, filename)
    notify('批量导出报告完成', 'success', `${filename} · ${rows.length} 个候选 · 含对比.csv`, '/report')
    ElMessage.success(`已导出 ${rows.length} 个候选的对比包`)
    batchDlg.value = false
  } catch (err) {
    console.error('[batchExport]', err)
    ElMessage.error('批量导出失败：' + (err?.message || err))
    notify('批量导出报告失败', 'error', err?.message || String(err), '/report')
  } finally {
    batchExporting.value = false
  }
}

function print() {
  window.print()
}

async function exportPackage() {
  exporting.value = true
  try {
    const result = await exportAcceptancePackage({
      findings,
      deliverables,
      kpi,
      meta: {
        reportNo: REPORT_NO,
        project: project.value.name,
        projectId: project.value.id,
        candidate: project.value.candidate,
        candidateSha: 'a91f4c2e…7b9d',
        standardVersion: 'V1.0.0',
        standardBinding: 'bf31…9a2c',
        evidenceHash: '4e81…c03d',
        generatedAt: '2026-12-08 15:40',
        mode: '单人模式',
        preparedBy: session.user?.name || '验收方',
        releasable: false,
      },
    })
    notify('验收包已导出', 'success', result.filename, '/report')
    logAudit('导出验收包', result.filename, '含报告/缺口/交付物/证据索引/manifest')
  } catch (err) {
    console.error('[exportAcceptancePackage]', err)
    ElMessage.error('导出失败：' + (err?.message || err))
    notify('验收包导出失败', 'error', err?.message || String(err), '/report')
  } finally {
    exporting.value = false
  }
}
</script>

<style scoped>
.report-page { max-width: 960px; margin: 0 auto; }
.report.print-doc { max-width: 900px; margin: 0 auto; }

.doc-head {
  display: flex; justify-content: space-between; align-items: flex-start; gap: 16px;
  border-bottom: 2px solid #1f2937; padding-bottom: 10px;
}
.doc-kicker { color: var(--ah-text-3); font-size: 11px; letter-spacing: .5px; }
.report .doc-head h1 { margin: 4px 0; }
.doc-no { color: var(--ah-text-2); font-size: 12px; margin-top: 2px; }
.doc-demo {
  flex: 0 0 auto; border: 1px dashed #d97706; color: #b45309; background: #fffbeb;
  padding: 7px 10px; font-size: 11px; line-height: 1.5; text-align: center; white-space: nowrap;
}
.doc-foot {
  margin-top: 22px; padding-top: 8px; border-top: 1px solid #e5e7eb;
  display: flex; justify-content: space-between; gap: 10px; font-size: 11px; color: var(--ah-text-2);
}
.signature-statement {
  margin-top: 10px; padding: 8px 10px; background: #f8fafc; border: 1px solid var(--ah-border);
  border-radius: 6px; font-size: 12px; color: #4b5563; line-height: 1.7;
}
.sign-grid { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 18px; margin-top: 16px; }
.sign-grid > div { border-top: 1px solid #9ca3af; padding-top: 8px; min-height: 66px; font-size: 12.5px; }
.sign-role { font-weight: 600; color: #374151; }
.sign-line { height: 28px; }
.sign-date { color: var(--ah-text-2); font-size: 12px; }

@media print {
  .report-page { max-width: none; }
  .report.print-doc { padding-bottom: 16mm !important; }
  .report .doc-foot {
    position: fixed; left: 0; right: 0; bottom: 0;
    background: #fff; padding: 6px 12mm;
  }
  .sign-grid { break-inside: avoid; page-break-inside: avoid; }
  .report table { page-break-inside: avoid; }
}
</style>
