<template>
  <div>
    <!-- A. 签字前置校验：5 项硬门槛逐条比对，先告诉人「卡在哪」，再谈按钮 -->
    <div class="card">
      <div class="card-h">
        <b>签字前置校验</b>
        <span class="sub">5 项硬门槛逐条比对；任一项不通过，签字按钮禁用并在此写明卡点</span>
        <span class="right">
          <el-tag size="small" :type="allPass ? 'success' : 'danger'" effect="plain">
            {{ allPass ? '前置校验通过' : `不可签字 · ${blockers.length} / ${checks.length} 项未通过` }}
          </el-tag>
        </span>
      </div>

      <div class="gate-summary" :class="allPass ? 'ok' : 'bad'" role="status">
        <el-icon><component :is="allPass ? 'CircleCheckFilled' : 'WarningFilled'" /></el-icon>
        <span class="gate-summary-t">{{ summaryText }}</span>
      </div>

      <el-table :data="checks" size="small" :row-class-name="rowClass" style="margin-top: 8px">
        <el-table-column label="#" width="46" align="center">
          <template #default="{ row }">
            <span class="mono">{{ row.no }}</span>
          </template>
        </el-table-column>
        <el-table-column label="校验项" min-width="250">
          <template #default="{ row }">
            <div class="chk-t">{{ row.title }}</div>
            <div class="cell-sub">{{ row.desc }}</div>
          </template>
        </el-table-column>
        <el-table-column label="当前值" min-width="280">
          <template #default="{ row }">
            <div class="val-strong" :class="{ 'val-bad': !row.ok }">{{ row.value }}</div>
            <div v-if="row.sub" class="cell-sub">{{ row.sub }}</div>
          </template>
        </el-table-column>
        <el-table-column label="门槛" width="190">
          <template #default="{ row }">
            <div class="mono">{{ row.threshold }}</div>
            <div v-if="row.gate" class="cell-sub">{{ row.gate }}</div>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="88" align="center">
          <template #default="{ row }">
            <el-tag size="small" :type="row.tone.type" effect="plain">{{ row.tone.label }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="操作" width="104" align="right">
          <template #default="{ row }">
            <el-button link type="primary" size="small" @click="go(row.to)">{{ row.action }}</el-button>
          </template>
        </el-table-column>
      </el-table>

      <div class="sign-bar">
        <el-tooltip :disabled="signable" :content="signTip" placement="top">
          <span class="sign-btn-wrap">
            <el-button type="primary" :disabled="!signable" @click="doSign">签字确认</el-button>
          </span>
        </el-tooltip>
        <span class="sign-why" :class="{ bad: !signable }">{{ signReason }}</span>
        <span class="spacer"></span>
        <span class="hint">{{ candidateHint }}</span>
      </div>
    </div>

    <!-- C1. 原有：签字与快照 -->
    <div class="card">
      <div class="card-h">
        <b>签字与快照</b>
        <span class="sub">签的是「证据包哈希 + 候选版本 + 标准绑定」，不是「整个项目」</span>
        <span class="right">
          <el-tag size="small" :type="allPass ? 'success' : 'info'" effect="plain">{{ allPass ? '可签字' : '当前不可签字' }}</el-tag>
        </span>
      </div>

      <el-table :data="rows" size="small">
        <el-table-column prop="id" label="签字ID" width="90" />
        <el-table-column prop="role" label="角色" width="90" />
        <el-table-column prop="version" label="候选版本" width="100" />
        <el-table-column label="证据包哈希" min-width="140">
          <template #default="{ row }"><span class="mono">{{ row.evidenceHash }}</span></template>
        </el-table-column>
        <el-table-column label="标准绑定" width="130">
          <template #default="{ row }"><span class="mono">{{ row.standardBinding }}</span></template>
        </el-table-column>
        <el-table-column label="模式" width="100">
          <template #default="{ row }">
            <el-tag size="small" type="warning" effect="plain">{{ row.mode }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="at" label="时间" width="140" />
        <el-table-column label="状态" width="150">
          <template #default="{ row }">
            <el-tag size="small" type="info" effect="plain">{{ row.status }}</el-tag>
          </template>
        </el-table-column>
      </el-table>

      <div v-if="localAdded" class="hint" style="margin-top: 8px">
        本次新增记录只存在当前页面（刷新即失，未落盘）；「证据包哈希」暂以候选版本 SHA 前缀占位，真实 manifest.sha256 由导出证据包时生成。
      </div>

      <el-alert
        type="info" :closable="false" show-icon style="margin-top: 8px"
        title="本签字为项目内部确认，不构成《中华人民共和国电子签名法》意义上的可靠电子签名，不对第三方产生法律约束力；对外交付效力以另行签署的合同为准。"
      />
    </div>

    <!-- C2/C3. 原有：签字声明（固定措辞）+ 快照包含什么 -->
    <div class="grid g2" style="margin-top: 6px">
      <div class="card">
        <div class="card-h"><b>签字声明（固定措辞）</b></div>
        <div class="card" style="background: #f8fafc; padding: 12px">
          <div style="font-size: 13px; line-height: 1.9">{{ fixedWording }}</div>
        </div>
        <div class="hint" style="margin-top: 8px">
          措辞刻意避免「本人保证产品无缺陷」：结论有合同效力，必须把责任边界写清，否则没人敢签。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>快照包含什么（可重放）</b></div>
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="候选版本">C-ENG-100 / 1.0.0 / a91f4c2e…7b9d</el-descriptions-item>
          <el-descriptions-item label="标准绑定哈希">bf31…9a2c（PACK-CORP-1.0.0 + 2 个）</el-descriptions-item>
          <el-descriptions-item label="证据包哈希">4e81…c03d（manifest.sha256）</el-descriptions-item>
          <el-descriptions-item label="采样">P0 100% / P1 30% / P2 10%，种子 20261207</el-descriptions-item>
          <el-descriptions-item label="门禁结论">G1 达标 · G3 未达标（2 项）</el-descriptions-item>
        </el-descriptions>
        <div class="hint" style="margin-top: 8px">
          半年后有人问「当时为什么放行」→ 用快照重建当时的只读视图，<b>不复制大文件，只存 manifest + 引用</b>。
        </div>
      </div>
    </div>

    <!-- C4. 原有：事后可验 -->
    <div class="card">
      <div class="card-h"><b>事后可验</b><span class="sub">任何人可用签字记录里的哈希重算当前证据包</span></div>
      <pre class="mono" style="background: #f8fafc; border: 1px solid var(--ah-border); border-radius: 8px; padding: 10px; margin: 0">accepthub verify S-0001
→ 证据包哈希  一致 ✓
→ 标准绑定    一致 ✓
→ 候选版本    已被 1.0.1 取代（S-0001 保留，标记 superseded）</pre>
    </div>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { canWrite, isClient, logAudit, notify } from '@/stores/app'
import { validReviews } from '@/stores/intake'
import { session } from '@/auth/session'
import { deliverables, findings, gates, kpi, signatures, waivers } from '@/data/mock'
import { workspace } from '@/stores/workspace'
import { prefs } from '@/stores/prefs'

const router = useRouter()
const go = (to) => router.push(to)

// ---------------- 工具 ----------------
const num = (v) => (Number.isFinite(Number(v)) ? Number(v) : 0)
const fmtPct = (v) => `${(num(v) * 100).toFixed(1).replace(/\.0$/, '')}%`
const short = (s) => {
  const t = String(s || '')
  return t.length > 12 ? `${t.slice(0, 4)}…${t.slice(-4)}` : t
}
const nowText = () => {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

// ---------------- 门槛：从「设置 → 门槛与阈值」读取，不再写死 ----------------
// prefs 由设置页维护（默认值见 stores/prefs.js）；保存后本页校验立即重算。
const EVIDENCE_GATE = computed(() => num(prefs.evidenceRate) / 100) // 证据完整率门槛，默认 95%
const WAIVER_DAYS = computed(() => num(prefs.waiverWarnDays)) // 豁免剩余天数门槛，默认 30 天
const WAIVER_SOON_DAYS = computed(() => WAIVER_DAYS.value + 15) // 仅用于「提示」态的提前量

// ---------------- 取数：全部从既有数据推导 ----------------
const frozenCandidates = computed(() => workspace.candidates.filter((c) => c.status === '冻结'))
const currentFrozen = computed(() => frozenCandidates.value[0] || null)

const p0Open = computed(
  () => findings.filter((f) => f.sev === 'P0' && f.status !== '已关闭' && f.status !== '已豁免'),
)

const evidenceRate = computed(() => num(kpi.evidenceRate))

const deliverTotal = computed(() => deliverables.length)
const deliverDone = computed(() => deliverables.filter((d) => d.status === '已接收').length)
const deliverRate = computed(() => (deliverTotal.value ? deliverDone.value / deliverTotal.value : 0))

const waiversDue = computed(() => waivers.filter((w) => num(w.daysLeft) <= WAIVER_DAYS.value))
const waiversSoon = computed(
  () => waivers.filter((w) => num(w.daysLeft) > WAIVER_DAYS.value && num(w.daysLeft) <= WAIVER_SOON_DAYS.value),
)
const nearestDueDays = computed(() =>
  waiversDue.value.reduce((m, w) => Math.min(m, num(w.daysLeft)), Infinity),
)

/** 门禁表里的同项结论（有则附在门槛下方，便于对账） */
const gateRef = (keyword) => {
  const g = gates.find((x) => String(x.item).includes(keyword))
  return g ? `${g.id} · ${g.result}` : ''
}

// ---------------- A. 5 项校验 ----------------
const checks = computed(() => {
  const list = []

  // 1 候选版本已冻结
  const frozenLabel = frozenCandidates.value.map((c) => `${c.id} / ${c.version}`).join('、')
  list.push({
    no: 1,
    key: 'freeze',
    title: '候选版本已冻结',
    desc: '冻结后才允许取证与签字；冻结后任何改动都必须换新版本号',
    value: frozenCandidates.value.length
      ? `${frozenCandidates.value.length} 个已冻结：${frozenLabel}`
      : `0 个已冻结（共 ${workspace.candidates.length} 个候选，状态均非「冻结」）`,
    sub: currentFrozen.value ? `SHA ${short(currentFrozen.value.sha)}` : '没有可锚定的证据版本',
    threshold: '≥ 1 个 status=冻结',
    gate: '',
    ok: frozenCandidates.value.length > 0,
    short: `候选版本未冻结（${frozenCandidates.value.length} 个已冻结）`,
    to: '/projects',
    action: '去冻结',
  })

  // 2 P0 缺口清零
  const p0Ids = p0Open.value.map((f) => f.id).join('、')
  list.push({
    no: 2,
    key: 'p0',
    title: 'P0 缺口清零',
    desc: 'sev=P0 且状态不是「已关闭 / 已豁免」的缺口数必须为 0',
    value: `${p0Open.value.length} 条未清零`,
    sub: p0Ids ? `涉及 ${p0Ids}` : '无未关闭的 P0',
    threshold: '= 0 条',
    gate: gateRef('P0 缺口清零'),
    ok: p0Open.value.length === 0,
    short: `P0 未清零（${p0Open.value.length} 条）`,
    to: '/findings',
    action: '去处理',
  })

  // 3 证据完整率
  const evidenceGap = Math.max(0, EVIDENCE_GATE.value - evidenceRate.value)
  list.push({
    no: 3,
    key: 'evidence',
    title: `证据完整率 ≥ ${fmtPct(EVIDENCE_GATE.value)}`,
    desc: '每条结论都要有证据 + 哈希；当前值取 kpi.evidenceRate',
    value: `证据完整率 ${fmtPct(evidenceRate.value)}`,
    sub:
      evidenceRate.value >= EVIDENCE_GATE.value
        ? `已过门槛，仍有 ${fmtPct(1 - evidenceRate.value)} 的结论缺证据`
        : `距门槛还差 ${fmtPct(evidenceGap)}`,
    threshold: `≥ ${fmtPct(EVIDENCE_GATE.value)}`,
    gate: gateRef('证据完整率'),
    ok: evidenceRate.value >= EVIDENCE_GATE.value,
    // 已达门槛但未满 100%：给「提示」，不阻断签字
    warn: evidenceRate.value >= EVIDENCE_GATE.value && evidenceRate.value < 1,
    short: `证据完整率 ${fmtPct(evidenceRate.value)} < ${fmtPct(EVIDENCE_GATE.value)}`,
    to: '/findings',
    action: '去补证据',
  })

  // 4 交付物齐套
  const deliverMissing = deliverTotal.value - deliverDone.value
  list.push({
    no: 4,
    key: 'deliver',
    title: '交付物齐套',
    desc: 'deliverables 中「已接收」的数量 / 总数必须达到 100%',
    value: `${deliverDone.value} / ${deliverTotal.value} 已接收（${fmtPct(deliverRate.value)}）`,
    sub: deliverMissing ? `未接收 ${deliverMissing} 项` : '全部已接收',
    threshold: '= 100%（全部已接收）',
    gate: gateRef('交付物'),
    ok: deliverRate.value >= 1,
    short: `交付物未齐套（${deliverDone.value}/${deliverTotal.value} 已接收）`,
    to: '/deliverables',
    action: '去提交',
  })

  // 5 无到期豁免
  const dueLabel = waiversDue.value.map((w) => `${w.id} 剩 ${num(w.daysLeft)} 天`).join('、')
  list.push({
    no: 5,
    key: 'waiver',
    title: '无到期豁免',
    desc: `daysLeft ≤ ${WAIVER_DAYS.value} 的豁免必须先复审；到期未复审将自动回到阻断项`,
    value: waiversDue.value.length
      ? `${waiversDue.value.length} 条 ≤ ${WAIVER_DAYS.value} 天`
      : `0 条 ≤ ${WAIVER_DAYS.value} 天`,
    sub: dueLabel || (waiversSoon.value.length
      ? `另有 ${waiversSoon.value.length} 条将在 ${WAIVER_SOON_DAYS.value} 天内到期（提示）`
      : '无即将到期豁免'),
    threshold: `= 0 条（≤ ${WAIVER_DAYS.value} 天）`,
    gate: '',
    ok: waiversDue.value.length === 0,
    warn: waiversDue.value.length === 0 && waiversSoon.value.length > 0,
    short: `有 ${waiversDue.value.length} 条豁免 ${WAIVER_DAYS.value} 天内到期${waiversDue.value.length ? `（最近 ${num(nearestDueDays.value)} 天）` : ''}`,
    to: '/waivers',
    action: '去复审',
  })

  // 6 独立复核记录（单人+AI 的"独立性"来源：复核者 ≠ 提交者，且带可复算证据）
  const revs = validReviews()
  const revOk = revs.length
  list.push({
    no: 6,
    key: 'review',
    title: '独立复核记录',
    desc: 'P0 结论必须有复核者 ≠ 提交者、结论为「一致」的记录（脚本/独立AI/外部顾问均可），并附可复算证据',
    value: revOk ? `${revOk} 条（结论一致）` : '0 条',
    sub: revOk
      ? revs.slice(0, 3).map((r) => `${r.id} · ${r.reviewer} · ${r.verdict}`).join('；')
      : '没有独立复核记录：相当于"自己说自己通过"',
    threshold: '≥ 1 条',
    gate: '',
    ok: revOk > 0,
    warn: false,
    short: revOk ? '' : '缺独立复核记录（复核者≠提交者 + 可复算证据）',
    to: '/intake',
    action: '去录入复核',
  })

  return list.map((c) => ({
    ...c,
    tone: !c.ok
      ? { label: '不通过', type: 'danger' }
      : c.warn
        ? { label: '提示', type: 'warning' }
        : { label: '通过', type: 'success' },
  }))
})

const blockers = computed(() => checks.value.filter((c) => !c.ok))
const warnings = computed(() => checks.value.filter((c) => c.ok && c.warn))
const allPass = computed(() => blockers.value.length === 0)

// ---------------- 总结句：一句话说清卡在哪 ----------------
const summaryText = computed(() => {
  const cand = currentFrozen.value
    ? `（候选 ${currentFrozen.value.id} / ${currentFrozen.value.version}）`
    : ''
  if (allPass.value) {
    const extra = warnings.value.length ? `，其中 ${warnings.value.length} 项提示不阻断签字` : ''
    return `可以签字：${checks.value.length} 项前置校验全部通过${extra}${cand}`
  }
  return `不可签字：${blockers.value.map((c) => c.short).join('、')}`
})

// ---------------- B/D. 按钮状态机 ----------------
const signable = computed(() => allPass.value && canWrite.value && !isClient.value)

const signReason = computed(() => {
  if (isClient.value) return '甲方只读：不能签字'
  if (!canWrite.value) return `当前角色（${session.user?.roleName || '未登录'}）只读：不能签字`
  if (blockers.value.length) {
    const first = blockers.value[0]
    const rest = blockers.value.length > 1 ? `，另有 ${blockers.value.length - 1} 项未通过` : ''
    return `第一条阻塞：第 ${first.no} 项「${first.title}」— ${first.short}${rest}`
  }
  return `${checks.value.length} 项前置校验全部通过，可以签字`
})

const signTip = computed(() => {
  if (isClient.value) return '甲方账号只读：可以查看校验结果，不能签字'
  if (!canWrite.value) return '当前角色没有签字权限'
  if (!blockers.value.length) return '点击填写签字声明/意见（必填 ≥ 6 字）'
  return blockers.value.map((c) => `${c.no}. ${c.title}：${c.short}`).join('；')
})

const candidateHint = computed(() =>
  currentFrozen.value
    ? `签字对象：${currentFrozen.value.id} / 版本 ${currentFrozen.value.version}`
    : '没有冻结候选：签字没有锚点',
)

// ---------------- B. 本地签字记录 ----------------
const rows = ref(signatures.map((s) => ({ ...s })))
const fixedWording = signatures[0]?.declared || ''
const localAdded = ref(false)

function nextSignatureId() {
  const max = rows.value.reduce((m, r) => Math.max(m, Number(String(r.id).replace(/\D/g, '')) || 0), 0)
  return 'S-' + String(max + 1).padStart(4, '0')
}

async function doSign() {
  if (!signable.value) {
    ElMessage.warning(signReason.value)
    return
  }
  const cand = currentFrozen.value
  let declaration = ''
  try {
    const { value } = await ElMessageBox.prompt(
      '签字声明/意见为必填项（至少 6 个字）。提交后写入审计日志，并作为该候选版本的签字记录留存。',
      `确认签字：${cand.id} / ${cand.version}`,
      {
        confirmButtonText: '确认签字',
        cancelButtonText: '取消',
        inputType: 'textarea',
        inputPlaceholder: '例如：证据包已核验，残余风险已知悉，同意放行',
        inputValidator: (v) => (String(v || '').trim().length >= 6 ? true : '签字声明至少 6 个字'),
      },
    )
    declaration = String(value).trim()
  } catch {
    return // 取消：静默返回
  }

  const target = `${cand.id} / ${cand.version}`
  logAudit('签字', target, declaration)
  notify('签字完成', 'success', `${target} · ${declaration}`, '/signatures')

  rows.value.unshift({
    id: nextSignatureId(),
    role: session.user?.roleName || '—',
    candidate: cand.id,
    version: cand.version,
    snapshot: short(cand.sha),
    standardBinding: signatures[0]?.standardBinding || '—',
    evidenceHash: short(cand.sha),
    declared: declaration,
    at: nowText(),
    mode: '单人模式',
    status: '有效',
  })
  localAdded.value = true
  ElMessage.success('签字完成：已写入审计日志与消息中心')
}

function rowClass({ row }) {
  return row.ok ? '' : 'gate-row-bad'
}
</script>

<style scoped>
.gate-summary {
  display: flex;
  align-items: flex-start;
  gap: 8px;
  padding: 6px 12px;
  border-radius: 8px;
  font-size: 13px;
  line-height: 1.75;
}
.gate-summary .el-icon {
  margin-top: 3px;
  flex: 0 0 auto;
}
.gate-summary.bad {
  background: #fef2f2;
  border: 1px solid #fecaca;
  color: #b91c1c;
}
.gate-summary.ok {
  background: #f0fdf4;
  border: 1px solid #bbf7d0;
  color: #15803d;
}
.gate-summary-t {
  font-weight: 600;
}

.chk-t {
  font-weight: 600;
  font-size: 13px;
}
.cell-sub {
  color: var(--ah-text-2);
  font-size: 12px;
  line-height: 1.6;
  margin-top: 2px;
}
.val-strong {
  font-size: 13px;
  font-weight: 600;
}
.val-bad {
  color: var(--ah-danger);
}

.sign-bar {
  display: flex;
  align-items: center;
  gap: 10px;
  flex-wrap: wrap;
  margin-top: 6px;
  padding-top: 8px;
  border-top: 1px dashed var(--ah-border);
}
.sign-btn-wrap {
  display: inline-flex;
}
.sign-why {
  font-size: 12.5px;
  color: var(--ah-text-2);
  line-height: 1.6;
}
.sign-why.bad {
  color: var(--ah-danger);
  font-weight: 600;
}

:deep(.el-table__row.gate-row-bad) {
  background: #fffafa;
}

/* 本页表格较密：压缩单元格上下留白，保证 1600×1150 内四块原有内容都可见 */
:deep(.el-table .el-table__cell) {
  padding-top: 3px;
  padding-bottom: 3px;
}
</style>
