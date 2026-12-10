// 验收包导出：纯函数生成 report.html / 缺口清单 / 交付物清单 / 证据索引 / manifest，
// 复用 @/utils/zip（store 模式）打包并用 download 触发下载。不引入第三方依赖。
//
// 注意：证据文件本身不随包提供，索引中的 SHA256 留空为「—」，并单列标注；
// manifest.sha256 只登记随包提供的 4 个文件，不包含 manifest 自身（避免自引用）。

import { makeZip, download } from '@/utils/zip'

export const DEMO_NOTE = '演示数据，非真实验收结论'

// 屏幕预览与打印共用的 A4 纸面样式；验收单 / 整改通知单 / 导出报告都复用。
export const PAPER_CSS = `
.paper-stage { padding: 2px 0 28px; }
.paper-toolbar { display: flex; flex-wrap: wrap; align-items: center; gap: 10px; margin-bottom: 12px; }
.print-doc.paper {
  width: 210mm;
  min-height: 297mm;
  margin: 0 auto;
  padding: 18mm 16mm 14mm;
  background: #fff;
  color: #111827;
  border: 1px solid #e5e7eb;
  border-radius: 4px;
  box-shadow: 0 10px 30px rgba(15, 23, 42, .10), 0 2px 6px rgba(15, 23, 42, .05);
  font-family: "Microsoft YaHei", "PingFang SC", "Helvetica Neue", Arial, sans-serif;
  font-size: 12pt;
  line-height: 1.62;
  display: flex;
  flex-direction: column;
  box-sizing: border-box;
}
.print-doc.paper * { box-sizing: border-box; }
.print-doc.paper .doc-head {
  display: flex; justify-content: space-between; align-items: flex-start; gap: 16px;
  border-bottom: 2px solid #111827; padding-bottom: 10px;
}
.print-doc.paper .doc-kicker { color: #6b7280; font-size: 9pt; letter-spacing: .6px; }
.print-doc.paper .doc-title { margin: 4px 0; font-size: 22pt; line-height: 1.15; letter-spacing: 1px; font-weight: 700; }
.print-doc.paper .doc-no { color: #4b5563; font-size: 10pt; }
.print-doc.paper .doc-stamp {
  flex: 0 0 auto; padding: 8px 12px; border: 1px dashed #d97706; color: #b45309;
  background: #fffbeb; font-size: 9pt; line-height: 1.5; text-align: center; white-space: nowrap;
}
.print-doc.paper .doc-meta-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 6px 18px; margin: 12px 0 4px; font-size: 10pt; }
.print-doc.paper .doc-meta-grid > div { display: flex; gap: 8px; border-bottom: 1px dotted #e5e7eb; padding: 3px 0; }
.print-doc.paper .doc-meta-grid span { color: #6b7280; flex: 0 0 70px; }
.print-doc.paper .doc-section { margin-top: 16px; }
.print-doc.paper .doc-section h2 { font-size: 12pt; margin: 0 0 7px; padding-left: 8px; border-left: 3px solid #2563eb; line-height: 1.3; }
.print-doc.paper .doc-table { width: 100%; border-collapse: collapse; font-size: 9.5pt; }
.print-doc.paper .doc-table th,
.print-doc.paper .doc-table td { border: 1px solid #d1d5db; padding: 4px 6px; text-align: left; vertical-align: top; }
.print-doc.paper .doc-table th { background: #f3f4f6; font-weight: 600; }
.print-doc.paper .doc-sub { color: #6b7280; font-size: 8.5pt; line-height: 1.55; margin-top: 2px; }
.print-doc.paper .ta-c { text-align: center; }
.print-doc.paper .doc-verdict { display: inline-block; padding: 1px 7px; border-radius: 3px; font-weight: 600; white-space: nowrap; }
.print-doc.paper .doc-verdict.ok { color: #15803d; background: #f0fdf4; border: 1px solid #bbf7d0; }
.print-doc.paper .doc-verdict.warn { color: #b45309; background: #fffbeb; border: 1px solid #fde68a; }
.print-doc.paper .doc-verdict.bad { color: #b91c1c; background: #fef2f2; border: 1px solid #fecaca; }
.print-doc.paper .doc-verdict.info { color: #1d4ed8; background: #eff6ff; border: 1px solid #bfdbfe; }
.print-doc.paper .doc-verdict-box {
  border: 1px solid #fde68a; background: #fffbeb; color: #92400e;
  padding: 9px 11px; border-radius: 4px; font-size: 10.5pt; line-height: 1.65;
}
.print-doc.paper .doc-verdict-box.bad { border-color: #fecaca; background: #fef2f2; color: #991b1b; }
.print-doc.paper .doc-verdict-box b { display: block; margin-bottom: 2px; }
.print-doc.paper .doc-note {
  border: 1px solid #e5e7eb; background: #f9fafb; color: #374151;
  padding: 8px 10px; border-radius: 4px; font-size: 9.5pt; line-height: 1.65;
}
.print-doc.paper .doc-list { margin: 6px 0 0; padding-left: 20px; font-size: 10pt; line-height: 1.7; }
.print-doc.paper .doc-list li { margin: 2px 0; }
.print-doc.paper .doc-sign { display: grid; grid-template-columns: 1fr 1fr; gap: 18px; margin-top: 8px; }
.print-doc.paper .doc-sign.three { grid-template-columns: repeat(3, 1fr); }
.print-doc.paper .sign-cell { border: 1px solid #d1d5db; padding: 9px 10px; min-height: 88px; font-size: 9.5pt; }
.print-doc.paper .sign-role { color: #374151; font-weight: 600; }
.print-doc.paper .sign-line { border-bottom: 1px solid #9ca3af; height: 34px; margin: 6px 0; }
.print-doc.paper .sign-date { color: #6b7280; font-size: 9pt; }
.print-doc.paper .doc-declaration {
  margin: 10px 0 0; padding: 8px 10px; border: 1px solid #e5e7eb; background: #f9fafb;
  color: #4b5563; font-size: 8.5pt; line-height: 1.65;
}
.print-doc.paper .doc-foot {
  margin-top: auto; padding-top: 8px; border-top: 1px solid #e5e7eb;
  display: flex; justify-content: space-between; gap: 10px; font-size: 8.5pt; color: #6b7280;
}
.print-doc.paper .mono { font-family: Consolas, "Courier New", monospace; font-size: inherit; }
@media print {
  .paper-toolbar, .no-print { display: none !important; }
  .paper-stage { padding: 0 !important; }
  .print-doc.paper {
    width: auto !important; min-height: 0 !important; margin: 0 !important;
    padding: 0 0 14mm !important; border: 0 !important; border-radius: 0 !important;
    box-shadow: none !important;
  }
  .print-doc.paper .doc-foot {
    position: fixed; left: 0; right: 0; bottom: 0;
    background: #fff; padding: 5px 0 0;
  }
  .print-doc.paper .doc-section,
  .print-doc.paper .doc-table tr,
  .print-doc.paper .sign-cell,
  .print-doc.paper .doc-verdict-box { break-inside: avoid; page-break-inside: avoid; }
  .print-doc.paper .doc-section h2 { break-after: avoid; page-break-after: avoid; }
  body { background: #fff !important; }
  @page { size: A4; margin: 16mm 14mm 20mm; }
}
`

const PAPER_STYLE_ID = 'ah-paper-css'

/** 在应用内注入一次 A4 纸面样式；导出独立 HTML 时直接复用 PAPER_CSS。 */
export function ensurePaperStyles() {
  if (typeof document === 'undefined') return
  if (document.getElementById(PAPER_STYLE_ID)) return
  const el = document.createElement('style')
  el.id = PAPER_STYLE_ID
  el.textContent = PAPER_CSS
  document.head.appendChild(el)
}

export function escapeHtml(value) {
  return String(value ?? '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;')
}

/** SHA-256（返回 64 位小写 hex）。字符串按 UTF-8 编码后计算。 */
export async function sha256Hex(input) {
  if (!globalThis.crypto?.subtle) {
    throw new Error('当前环境不支持 WebCrypto SHA-256（请使用 HTTPS 或 localhost 访问）')
  }
  const bytes = typeof input === 'string' ? new TextEncoder().encode(input) : input
  const digest = await crypto.subtle.digest('SHA-256', bytes)
  return Array.from(new Uint8Array(digest))
    .map((b) => b.toString(16).padStart(2, '0'))
    .join('')
}

function pad2(n) {
  return String(n).padStart(2, '0')
}

/** 20261208-1540 */
export function stamp(date = new Date()) {
  return (
    date.getFullYear() +
    pad2(date.getMonth() + 1) +
    pad2(date.getDate()) +
    '-' +
    pad2(date.getHours()) +
    pad2(date.getMinutes())
  )
}

/** 2026-12-08 15:40 */
export function humanTime(date = new Date()) {
  return (
    date.getFullYear() +
    '-' +
    pad2(date.getMonth() + 1) +
    '-' +
    pad2(date.getDate()) +
    ' ' +
    pad2(date.getHours()) +
    ':' +
    pad2(date.getMinutes())
  )
}

function safeName(value, fallback = '未标注版本') {
  const s = String(value ?? '').trim()
  if (!s) return fallback
  return s.replace(/[\\/:*?"<>|\s]+/g, '-')
}

function csvCell(value) {
  const s = String(value ?? '')
  return /[",\r\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s
}

function csvText(rows) {
  return '\ufeff' + rows.map((row) => row.map(csvCell).join(',')).join('\r\n') + '\r\n'
}

function isOpenFinding(f) {
  return f.status !== '已关闭' && f.status !== '已豁免'
}

function evidenceRows(findings) {
  const rows = []
  for (const f of findings) {
    for (const [i, file] of (f.evidence || []).entries()) {
      rows.push({
        id: `EV-${String(f.id || '').replace(/[^0-9]/g, '')}-${i + 1}`,
        file,
        finding: f.id,
        sha: '—',
        provided: '是（文件未随包提供，SHA256 待补）',
      })
    }
  }
  return rows
}

function buildGapCsv(findings) {
  const rows = [['编号', '标题', '严重度', '状态', '模块', '来源', '责任人', '修复版本', '证据数', '依据规则']]
  for (const f of findings) {
    rows.push([
      f.id,
      f.title,
      f.sev,
      f.status,
      f.module,
      f.source,
      f.owner,
      f.fixVer,
      (f.evidence || []).length,
      f.rule,
    ])
  }
  return csvText(rows)
}

function buildDeliverableCsv(deliverables) {
  const rows = [['编号', '名称', '阶段', '形态', 'SHA256', '接收人', '状态']]
  for (const d of deliverables) {
    rows.push([d.id, d.name, d.stage, d.kind, d.sha, d.receiver, d.status])
  }
  return csvText(rows)
}

function buildEvidenceCsv(findings) {
  const rows = [['证据ID', '文件名', '所属缺口', 'SHA256', '文件未随包提供']]
  for (const e of evidenceRows(findings)) {
    rows.push([e.id, e.file, e.finding, e.sha, e.provided])
  }
  return csvText(rows)
}

function buildReportHtml({ findings, deliverables, kpi, meta }) {
  const open = findings.filter(isOpenFinding)
  const p0 = open.filter((f) => f.sev === 'P0')
  const p1 = open.filter((f) => f.sev === 'P1')
  const p2 = open.filter((f) => f.sev === 'P2')
  const accepted = deliverables.filter((d) => d.status === '已接收').length
  const rate = Number.isFinite(Number(kpi.evidenceRate))
    ? Math.round(Number(kpi.evidenceRate) * 100)
    : Math.round((open.filter((f) => (f.evidence || []).length).length / Math.max(open.length, 1)) * 100)
  const gateText = kpi.gatesAll ? `${kpi.gatesPass ?? '—'} / ${kpi.gatesAll}` : '—'
  const demoNote = meta.demoNote || DEMO_NOTE

  const redlines = [
    ['P0 阻断未闭环', '1（F-0004 消息中心）', '0', '不通过'],
    ['P0 全部未闭环', `${p0.length}（含待复验）`, '0', '不通过'],
    ['证据完整率', `${rate}%`, '≥95%', '不通过'],
    ['STALE 证据', '0', '0', '通过'],
    ['豁免到期', '1（W-0001，23 天）', '0', '关注'],
    ['交付物齐套', '3 / 5 形态', '5 / 5', '不通过'],
  ]

  const decisions = [
    ['1', 'F-0004 消息中心', '本次补（约 1.5–2 天）／ 列为范围外并双签'],
    ['2', 'GATE-03 证据完整率 89%', '补 4 条证据 ／ 降门限（需记录理由）'],
    ['3', 'W-0001 中文路径', '接受豁免（12-31 复审）／ 改为自动选英文目录'],
  ]

  const samples = [
    ['P0', '100%', '3 / 3', '1 条未闭环'],
    ['P1', '30%', '4 / 12', '未发现新问题'],
    ['P2', '10%', '1 / 8', '未发现新问题'],
  ]

  return `<article class="print-doc paper report-export">
  <header class="doc-head">
    <div>
      <div class="doc-kicker">AcceptanceHub · 一页纸验收报告</div>
      <h1 class="doc-title">验收报告</h1>
      <div class="doc-no mono">报告编号：${escapeHtml(meta.reportNo)} · 项目：${escapeHtml(meta.project)}</div>
    </div>
    <div class="doc-stamp">${escapeHtml(demoNote)}</div>
  </header>

  <div class="doc-meta-grid">
    <div><span>候选版本</span><b class="mono">${escapeHtml(meta.candidate)}</b></div>
    <div><span>候选 SHA</span><b class="mono">${escapeHtml(meta.candidateSha)}</b></div>
    <div><span>标准版本</span><b class="mono">${escapeHtml(meta.standardVersion)}</b></div>
    <div><span>标准绑定</span><b class="mono">${escapeHtml(meta.standardBinding)}</b></div>
    <div><span>证据包哈希</span><b class="mono">${escapeHtml(meta.evidenceHash)}</b></div>
    <div><span>生成时间</span><b class="mono">${escapeHtml(meta.generatedAt)}</b></div>
    <div><span>模式</span><b>${escapeHtml(meta.mode)}</b></div>
    <div><span>出具人</span><b>${escapeHtml(meta.preparedBy)}</b></div>
  </div>

  <div class="doc-verdict-box ${meta.releasable ? '' : 'bad'}">
    <b>结论：${meta.releasable ? '可以放行' : '不可放行'} —— 阻断性 P0 缺口 1 条未闭环（F-0004 消息中心），证据完整率 ${rate}% &lt; 95%</b>
    <div>口径：阻断性 P0 指影响核心流程、必须闭环后才能交付的 P0。缺口账本全量未闭环 P0 共 ${p0.length} 条（含待复验），详见缺口清单.csv。</div>
  </div>

  <section class="doc-section">
    <h2>① 本次检查覆盖（报告永不空白）</h2>
    <table class="doc-table">
      <tr><th style="width:22%">项</th><th style="width:20%">数值</th><th>说明</th></tr>
      <tr><td>已检查</td><td>20 项</td><td>自动 8 · 任务 9 · 人工 3（基线检查集）</td></tr>
      <tr><td>覆盖域</td><td>9 / 12</td><td>未覆盖：搜索 · 批量 · 定时</td></tr>
      <tr><td>未闭环缺口</td><td>${open.length} 条</td><td>P0 ${p0.length}（含待复验）· P1 ${p1.length} · P2 ${p2.length}</td></tr>
      <tr><td>证据完整率</td><td>${rate}%</td><td>门限 ≥95%；缺证据项不得按通过计</td></tr>
      <tr><td>交付物</td><td>${accepted} / ${deliverables.length} 已接收</td><td>五形态齐套 3 / 5；GATE-04 未达标</td></tr>
      <tr><td>门禁</td><td>${gateText}</td><td>P0 清零、证据完整率、五形态交付均未达标</td></tr>
    </table>
  </section>

  <section class="doc-section">
    <h2>② 红线</h2>
    <table class="doc-table">
      <tr><th style="width:26%">项</th><th style="width:34%">当前</th><th style="width:16%">门限</th><th>判定</th></tr>
      ${redlines.map((r) => `<tr><td>${escapeHtml(r[0])}</td><td>${escapeHtml(r[1])}</td><td>${escapeHtml(r[2])}</td><td>${escapeHtml(r[3])}</td></tr>`).join('\n      ')}
    </table>
  </section>

  <section class="doc-section">
    <h2>③ 变化（对比 1.0.0）</h2>
    <table class="doc-table">
      <tr><th style="width:18%">类型</th><th>内容</th></tr>
      <tr><td>已修复</td><td>F-0001 忘记密码 · F-0002 背词下一组 · F-0003 不遮罩模式</td></tr>
      <tr><td>新增风险</td><td>F-0004 消息中心（P0）· F-0009 删除无撤销（P1）</td></tr>
      <tr><td>证据作废</td><td>旧候选 C-ENG-100 的 12 条证据已标记 superseded</td></tr>
    </table>
  </section>

  <section class="doc-section">
    <h2>④ 需要你决策（3 件）</h2>
    <table class="doc-table">
      <tr><th style="width:8%">#</th><th style="width:32%">事项</th><th>选项</th></tr>
      ${decisions.map((d) => `<tr><td class="ta-c">${escapeHtml(d[0])}</td><td>${escapeHtml(d[1])}</td><td>${escapeHtml(d[2])}</td></tr>`).join('\n      ')}
    </table>
  </section>

  <section class="doc-section">
    <h2>⑤ 抽样（他不可能看 2000 条）</h2>
    <table class="doc-table">
      <tr><th style="width:16%">级别</th><th style="width:18%">比例</th><th style="width:22%">抽样数</th><th>结论</th></tr>
      ${samples.map((s) => `<tr><td>${escapeHtml(s[0])}</td><td>${escapeHtml(s[1])}</td><td>${escapeHtml(s[2])}</td><td>${escapeHtml(s[3])}</td></tr>`).join('\n      ')}
    </table>
    <div class="doc-sub">抽样种子 20261207（可复算）。抽 8 条未发现问题时，残余缺陷率 ≤ 37.5%（95% 置信上限 3/N）。</div>
  </section>

  <section class="doc-section">
    <h2>⑥ 未验证项（不得按通过计）</h2>
    <table class="doc-table">
      <tr><th style="width:24%">项</th><th style="width:24%">状态</th><th>说明</th></tr>
      <tr><td>T-06 上传超限</td><td>未执行</td><td>无执行记录，不能计入覆盖率</td></tr>
      <tr><td>T-11 监听进程告警</td><td>未执行</td><td>无执行记录，F-0005 仍为修复中</td></tr>
      <tr><td>CAP-AUTH-004 会话超时</td><td>仅声明（L1）</td><td>只有代码声明，无超时响应证据</td></tr>
      <tr><td>CAP-OPS-021 备份恢复</td><td>无演练记录（L1）</td><td>有备份脚本，未做恢复演练</td></tr>
      <tr><td>BSL-017 运行探测</td><td>派单未回填</td><td>报告按「未验证」标注，不按通过处理</td></tr>
    </table>
    <div class="doc-note">未验证项不计入「通过」，也不用于冲抵 P0；复验必须换候选版本并附可复核证据。</div>
  </section>

  <section class="doc-section">
    <h2>⑦ 签字声明</h2>
    <div class="doc-note">
      本人已审阅该证据包（哈希 ${escapeHtml(meta.evidenceHash)}），就其中列明事项作出如下结论。<br />
      系统提供证据与缺口清单，<b>不替代专业判断</b>。
    </div>
    <div class="doc-declaration">
      本签字为项目内部确认，不构成《中华人民共和国电子签名法》意义上的可靠电子签名，不对第三方产生法律约束力；
      对外交付效力以另行签署的合同为准。因「不可放行」导致的延期，责任由签字人自行承担。
    </div>
    <div class="doc-sign three">
      <div class="sign-cell"><div class="sign-role">甲方（签字/盖章）</div><div class="sign-line"></div><div class="sign-date">日期：____年__月__日</div></div>
      <div class="sign-cell"><div class="sign-role">乙方（签字/盖章）</div><div class="sign-line"></div><div class="sign-date">日期：____年__月__日</div></div>
      <div class="sign-cell"><div class="sign-role">日期</div><div class="sign-line"></div><div class="sign-date mono">${escapeHtml(meta.generatedAt)}</div></div>
    </div>
  </section>

  <footer class="doc-foot">
    <span>${escapeHtml(demoNote)} · AcceptanceHub</span>
    <span>第 1 页 · 内容若跨页以打印预览为准（浏览器打印不支持自动页码，故不写「共 N 页」）</span>
  </footer>
</article>`
}

/**
 * 导出验收包（演示实现）。
 * @param {object} p
 * @param {Array} p.findings
 * @param {Array} p.deliverables
 * @param {object} p.kpi
 * @param {object} p.meta 报告编号 / 项目 / 候选版本 / 标准版本等
 * @returns {Promise<{filename: string, files: string[], hashes: object}>}
 */
export async function exportAcceptancePackage({
  findings = [],
  deliverables = [],
  kpi = {},
  meta = {},
} = {}) {
  const now = new Date()
  const m = {
    reportNo: meta.reportNo || 'AH-RPT-20261208-01',
    project: meta.project || 'EngRise 英语备考系统',
    projectId: meta.projectId || 'ENG',
    candidate: meta.candidate || '1.0.1',
    candidateSha: meta.candidateSha || 'a91f4c2e…7b9d',
    standardVersion: meta.standardVersion || 'V1.0.0',
    standardBinding: meta.standardBinding || 'bf31…9a2c',
    evidenceHash: meta.evidenceHash || '4e81…c03d',
    mode: meta.mode || '单人模式',
    preparedBy: meta.preparedBy || '验收方',
    generatedAt: meta.generatedAt || humanTime(now),
    demoNote: meta.demoNote || DEMO_NOTE,
    releasable: !!meta.releasable,
  }

  const contents = [
    [
      'report.html',
      standaloneHtml({
        title: `验收报告 ${m.reportNo}`,
        body: buildReportHtml({ findings, deliverables, kpi, meta: m }),
      }),
    ],
    ['缺口清单.csv', buildGapCsv(findings)],
    ['交付物清单.csv', buildDeliverableCsv(deliverables)],
    ['证据索引.csv', buildEvidenceCsv(findings)],
  ]

  const hashes = {}
  for (const [name, text] of contents) hashes[name] = await sha256Hex(text)

  // manifest 只包含随包提供的 4 个文件；不能包含自身哈希（自引用无解）。
  const manifest = contents.map(([name]) => `${hashes[name]}  ${name}`).join('\n') + '\n'

  const filename = `验收包_${safeName(m.candidate)}_${stamp(now)}.zip`
  const blob = makeZip(
    [
      ...contents.map(([name, data]) => ({ name, data })),
      { name: 'manifest.sha256', data: manifest },
    ],
    now,
  )
  download(blob, filename)

  return { filename, files: contents.map(([name]) => name).concat('manifest.sha256'), hashes, manifest }
}

/** 把一段已经在页面上排好版的文书包成独立可打印 HTML（Blob 导出用）。 */
export function standaloneHtml({ title = 'AcceptanceHub 文书', body = '', extraCss = '' } = {}) {
  return `<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${escapeHtml(title)}</title>
<style>
${PAPER_CSS}
${extraCss}
html, body { margin: 0; padding: 0; }
body { background: #eef1f6; padding: 24px 12px 40px; }
@media print { body { background: #fff; padding: 0; } }
</style>
</head>
<body>
${body}
</body>
</html>`
}
