<template>
  <div class="paper-stage">
    <div class="paper-toolbar no-print">
      <span class="hint">正式验收单 · 可打印 · 编号与签章区齐全</span>
      <el-tag size="small" type="warning" effect="plain">演示数据，非真实验收结论</el-tag>
      <el-tag v-if="isClient" size="small" type="info" effect="plain">甲方只读：本页仅打印 / 导出</el-tag>
      <span class="spacer"></span>
      <el-button size="small" @click="print">打印 / 另存为 PDF</el-button>
      <el-button size="small" type="primary" :loading="exporting" @click="exportHtml">导出为 HTML</el-button>
    </div>

    <article id="acceptance-letter-doc" class="print-doc paper letter-doc">
      <header class="doc-head">
        <div>
          <div class="doc-kicker">AcceptanceHub · 项目验收文书</div>
          <h1 class="doc-title">验收单</h1>
          <div class="doc-no mono">编号：{{ DOC_NO }}</div>
        </div>
        <div class="doc-stamp">演示数据<br />非真实验收结论</div>
      </header>

      <section class="doc-meta-grid">
        <div><span>项目名称</span><b>{{ project.name }}</b></div>
        <div><span>项目编号</span><b class="mono">{{ project.id }}</b></div>
        <div><span>候选版本</span><b class="mono">{{ project.candidate }}</b></div>
        <div><span>标准版本</span><b class="mono">V1.0.0</b></div>
        <div><span>验收日期</span><b class="mono">2026-12-08</b></div>
        <div><span>验收方式</span><b>文件审查 + 抽样复验</b></div>
      </section>

      <section class="doc-section">
        <h2>一、交付物验收</h2>
        <table class="doc-table">
          <thead>
            <tr>
              <th style="width: 8%">序号</th>
              <th>交付物</th>
              <th style="width: 15%">结论</th>
              <th style="width: 34%">备注</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="row in deliverableRows" :key="row.id">
              <td class="ta-c mono">{{ row.no }}</td>
              <td>
                <b>{{ row.name }}</b>
                <div class="doc-sub">{{ row.id }} · {{ row.stage }} · {{ row.kind }} · SHA {{ row.sha }}</div>
              </td>
              <td><span :class="['doc-verdict', row.tone]">{{ row.conclusion }}</span></td>
              <td class="doc-sub">{{ row.note }}</td>
            </tr>
          </tbody>
        </table>
      </section>

      <section class="doc-section">
        <h2>二、总体结论</h2>
        <div class="doc-verdict-box">
          <b>总体结论：有条件通过 —— P0 缺口 1 条未闭环</b>
          <div>
            阻断性 P0 为 F-0004「缺消息中心（异步事件全静默）」；缺口账本中全部未闭环 P0 共
            {{ p0OpenCount }} 条（含待复验 2 条），均列入遗留项与观察期整改。
          </div>
          <div>放行范围：仅限甲方内部试用与验收观察，不得对外交付或商用；P0 闭环并复验通过后方可转正式验收。</div>
          <div>证据口径：证据完整率 {{ evidenceRate }}%，低于 95% 门限；缺证据项不得按通过计。</div>
        </div>
      </section>

      <section class="doc-section">
        <h2>三、遗留项</h2>
        <table class="doc-table">
          <thead>
            <tr>
              <th style="width: 8%">#</th>
              <th style="width: 26%">事项</th>
              <th>要求</th>
              <th style="width: 18%">期限</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="(item, index) in leftovers" :key="item.key">
              <td class="ta-c mono">{{ index + 1 }}</td>
              <td>{{ item.title }}</td>
              <td>{{ item.require }}</td>
              <td class="mono">{{ item.due }}</td>
            </tr>
          </tbody>
        </table>
      </section>

      <section class="doc-section">
        <h2>四、观察期</h2>
        <div class="doc-note">
          自 <b class="mono">2026-12-08</b> 起 <b>30 个自然日</b>（至 <b class="mono">2027-01-07</b>）。
          观察期内出现新的 P0 或阻断性缺陷，甲方有权暂停试用、要求限期整改；整改完成后按新候选版本重新验收。
          观察期不代替正式验收，不因期满自动转为「通过」。
        </div>
      </section>

      <section class="doc-section">
        <h2>五、签章</h2>
        <div class="doc-sign">
          <div class="sign-cell">
            <div class="sign-role">甲方（签字/盖章）</div>
            <div class="sign-line"></div>
            <div class="sign-date">日期：____年__月__日</div>
          </div>
          <div class="sign-cell">
            <div class="sign-role">乙方（签字/盖章）</div>
            <div class="sign-line"></div>
            <div class="sign-date">日期：____年__月__日</div>
          </div>
        </div>
      </section>

      <p class="doc-declaration">本验收单为项目内部确认文件，不构成《中华人民共和国电子签名法》意义上的可靠电子签名。</p>

      <footer class="doc-foot">
        <span>演示数据，非真实验收结论 · AcceptanceHub</span>
        <span>验收单 {{ DOC_NO }}</span>
      </footer>
    </article>
  </div>
</template>

<script setup>
import { computed, onMounted, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { deliverables, findings, gates, kpi, projects } from '@/data/mock'
import { app, isClient, notify, logAudit } from '@/stores/app'
import { download } from '@/utils/zip'
import { ensurePaperStyles, standaloneHtml } from '@/utils/export-package'

const props = defineProps({
  project: { type: String, default: 'ENG' },
})

const DOC_NO = 'AH-ACC-20261208-01'
const exporting = ref(false)
const evidenceRate = Math.round(kpi.evidenceRate * 100)

onMounted(ensurePaperStyles)

const project = computed(
  () =>
    projects.find((p) => p.id === props.project) ||
    projects.find((p) => p.id === app.project) ||
    projects[0],
)

const p0OpenCount = computed(
  () => findings.filter((f) => f.sev === 'P0' && f.status !== '已关闭' && f.status !== '已豁免').length,
)

const deliverableRows = computed(() =>
  deliverables.map((d, index) => {
    let conclusion = d.status === '已接收' ? '通过' : '不通过'
    let tone = d.status === '已接收' ? 'ok' : 'bad'
    let note = d.status === '已接收' ? `已接收（接收人：${d.receiver}），文件与 SHA256 已登记` : '未提交：缺少实际产物与 SHA256，不能计入交付完成'

    if (d.id === 'D-08') {
      conclusion = '有条件通过'
      tone = 'warn'
      note = `已接收；证据完整率 ${evidenceRate}%（4 条缺证据），补证并复核后转「通过」`
    }

    return {
      no: index + 1,
      id: d.id,
      name: d.name,
      stage: d.stage,
      kind: d.kind,
      sha: d.sha,
      conclusion,
      tone,
      note,
    }
  }),
)

const leftovers = computed(() => {
  const gate03 = gates.find((g) => g.id === 'GATE-03')
  return [
    {
      key: 'F-0004',
      title: 'F-0004 消息中心（P0）',
      require: '补齐站内消息中心与异步事件通知，提交可复核证据；或列为范围外并双方书面双签',
      due: '2026-12-11',
    },
    {
      key: 'D-03..D-07',
      title: '五形态交付物 5 项未提交',
      require: '补交 NSIS / MSI / Portable / ZIP / Docker，并重算候选 SHA256；缺一即 GATE-04 不达标',
      due: '观察期内',
    },
    {
      key: 'GATE-03',
      title: gate03 ? `${gate03.id} ${gate03.item}` : 'GATE-03 证据完整率',
      require: `当前 ${evidenceRate}%，补 4 条证据至 ≥95%；降门限须记录理由并经甲方确认`,
      due: '2026-12-15',
    },
    {
      key: 'W-0001',
      title: 'W-0001 中文安装路径豁免',
      require: '2026-12-31 前复审；到期未复审自动阻断，不得默认续期',
      due: '2026-12-31',
    },
  ]
})

function print() {
  window.print()
}

function exportHtml() {
  exporting.value = true
  try {
    const node = document.getElementById('acceptance-letter-doc')
    if (!node) throw new Error('未找到验收单内容')
    const html = standaloneHtml({
      title: `验收单 ${DOC_NO}`,
      body: node.outerHTML,
    })
    const filename = `验收单_${DOC_NO}.html`
    download(new Blob([html], { type: 'text/html;charset=utf-8' }), filename)
    notify('验收单已导出', 'success', filename, '/acceptance-letter')
    logAudit('导出验收单', filename, '可打印 HTML（内部确认文件）')
  } catch (err) {
    console.error('[exportAcceptanceLetter]', err)
    ElMessage.error('导出失败：' + (err?.message || err))
  } finally {
    exporting.value = false
  }
}
</script>
