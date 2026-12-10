<template>
  <div>
    <!-- 0. 后端不可用：只读，且明确"不能签字"（绝不本地模拟签字） -->
    <el-alert
      v-if="state.offline"
      class="offline-bar"
      type="error"
      :closable="false"
      show-icon
      title="后端不可用，不能签字"
      description="签字与「可放行结论」由服务端计算并落库（db/007_signature.sql + POST /api/v1/signatures）。没有后端时本页只读：既不显示历史签字，也不允许用本地数据模拟一次签字。恢复后端后点「刷新」回到在线模式。"
    />
    <el-alert
      v-else-if="state.demoData"
      class="offline-bar"
      type="warning"
      :closable="false"
      show-icon
      title="项目/候选来自离线演示数据：签字会被服务端拒绝"
      description="候选版本必须真实存在于服务端（candidate.status=frozen）。请在「项目与候选」页连上后端后刷新本页。"
    />

    <!-- A. 签字前置校验：准入条件与当前值全部由服务端 GET /signatures/precheck 返回 -->
    <div class="card">
      <div class="card-h">
        <b>签字前置校验</b>
        <span class="sub">服务端逐条计算 5 项硬门槛；任一项不通过，签字按钮禁用并在此写明卡点与实际值</span>
        <span class="right">
          <el-tag size="small" effect="plain" type="info">{{ project || '未选项目' }}</el-tag>
          <el-tag size="small" :type="allPass ? 'success' : 'danger'" effect="plain">
            {{ statusTag }}
          </el-tag>
        </span>
      </div>

      <div class="row statusline">
        <span class="hint">候选版本</span>
        <el-select
          v-model="candidateId"
          size="small"
          style="width: 300px"
          placeholder="选择候选版本"
          @change="reload"
        >
          <el-option
            v-for="c in candidates"
            :key="c.id"
            :value="c.id"
            :label="`${c.id} / ${c.version} · ${c.status}`"
          />
        </el-select>
        <el-tag v-if="candidate" size="small" effect="plain" :type="candidate.status === '冻结' ? 'success' : 'info'">
          {{ candidate.status }}
        </el-tag>
        <span class="hint">数据源：{{ state.sourceLabel }}</span>
        <span class="spacer"></span>
        <el-button size="small" :loading="state.loading" @click="reload">刷新</el-button>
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
        <el-table-column label="当前值（服务端）" min-width="300">
          <template #default="{ row }">
            <div class="val-strong" :class="{ 'val-bad': !row.ok }">{{ row.value }}</div>
            <div v-if="row.sub" class="cell-sub">{{ row.sub }}</div>
          </template>
        </el-table-column>
        <el-table-column label="门槛" width="190">
          <template #default="{ row }">
            <div class="mono">{{ row.threshold }}</div>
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

      <!-- 提交失败：error + fixes 逐条（服务端 422 ACC-422-009 会带上每一项实际值） -->
      <el-alert
        v-if="lastError"
        class="err-bar"
        type="error"
        :closable="true"
        show-icon
        @close="lastError = null"
      >
        <template #title>
          <b>{{ lastError.error }}</b>
          <span v-if="lastError.code" class="mono">（{{ lastError.code }}）</span>
        </template>
        <div v-for="(f, i) in lastError.fixes" :key="i" class="err-fix">{{ i + 1 }}. {{ f }}</div>
        <div v-if="!lastError.fixes.length" class="err-fix">服务端未返回修正建议，请查看服务端日志。</div>
      </el-alert>

      <div class="sign-bar">
        <el-tooltip :disabled="signable" :content="signTip" placement="top">
          <span class="sign-btn-wrap">
            <el-button type="primary" :disabled="!signable" :loading="state.signing" @click="doSign">
              签字确认
            </el-button>
          </span>
        </el-tooltip>
        <span class="sign-why" :class="{ bad: !signable }">{{ signReason }}</span>
        <span class="spacer"></span>
        <span class="hint">{{ candidateHint }}</span>
      </div>
    </div>

    <!-- C1. 历史签字：来自 GET /api/v1/signatures（服务端唯一真源） -->
    <div class="card">
      <div class="card-h">
        <b>签字与快照</b>
        <span class="sub">签的是「候选版本 + 服务端准入依据快照」，不是「整个项目」；记录不可覆盖</span>
        <span class="right">
          <el-tag size="small" effect="plain" :type="rows.length ? 'success' : 'info'">
            {{ rows.length }} 条服务端签字
          </el-tag>
        </span>
      </div>

      <el-table :data="rows" size="small" empty-text="服务端还没有这个项目的签字记录">
        <el-table-column prop="id" label="签字ID" width="140" />
        <el-table-column label="项目 / 候选" min-width="180">
          <template #default="{ row }">
            <div class="mono">{{ row.project }} · {{ row.candidate }}</div>
            <div class="cell-sub">版本 {{ row.version }} · SHA {{ row.sha }}</div>
          </template>
        </el-table-column>
        <el-table-column label="结论" width="130">
          <template #default="{ row }">
            <el-tag size="small" :type="row.verdictType" effect="plain">{{ row.kindLabel }} / {{ row.verdictLabel }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="signerRole" label="签字人角色" width="110" />
        <el-table-column label="依据快照（服务端）" min-width="300">
          <template #default="{ row }">
            <span class="mono">{{ row.basisText }}</span>
          </template>
        </el-table-column>
        <el-table-column label="签字声明" min-width="200">
          <template #default="{ row }">{{ row.note || '—' }}</template>
        </el-table-column>
        <el-table-column prop="signedAt" label="时间（服务端）" width="150" />
      </el-table>

      <div class="hint" style="margin-top: 8px">
        每条签字的 basis_json 是**计算当时的快照**（P0 计数、待复核数、证据数、候选 SHA、时间）；
        事后回查「当时为什么放行」只看这份快照，不再重算。
      </div>

      <el-alert
        type="info" :closable="false" show-icon style="margin-top: 8px"
        title="本签字为项目内部确认，不构成《中华人民共和国电子签名法》意义上的可靠电子签名，不对第三方产生法律约束力；对外交付效力以另行签署的合同为准。"
      />
    </div>

    <!-- C2/C3. 签字声明（固定措辞）+ 快照包含什么 -->
    <div class="grid g2" style="margin-top: 6px">
      <div class="card">
        <div class="card-h"><b>签字声明（固定措辞）</b></div>
        <div class="card" style="background: #f8fafc; padding: 12px">
          <div style="font-size: 13px; line-height: 1.9">{{ fixedWording }}</div>
        </div>
        <div class="hint" style="margin-top: 8px">
          措辞刻意避免「本人保证产品无缺陷」：结论有合同效力，必须把责任边界写清，否则没人敢签。
          签字记录与声明由服务端写入 signature 表并追写审计链（action=signature.created）。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>快照包含什么（可重放）</b></div>
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="候选版本">{{ candidate ? `${candidate.id} / ${candidate.version}` : '—' }}</el-descriptions-item>
          <el-descriptions-item label="候选 SHA256">{{ candidate?.sha ? short(candidate.sha, 6) : '—' }}</el-descriptions-item>
          <el-descriptions-item label="未闭环 P0">{{ basisText('open_p0') }}</el-descriptions-item>
          <el-descriptions-item label="已 submit 未 verified">{{ basisText('submitted_unverified') }}</el-descriptions-item>
          <el-descriptions-item label="候选证据数">{{ basisText('evidence_total_candidate') }}</el-descriptions-item>
          <el-descriptions-item label="submit 引用缺失">{{ basisText('submit_evidence_missing') }}</el-descriptions-item>
          <el-descriptions-item label="计算时间">{{ state.checkedAt || '—' }}</el-descriptions-item>
        </el-descriptions>
        <div class="hint" style="margin-top: 8px">
          半年后有人问「当时为什么放行」→ 用 basis_json 重建当时的只读视图，<b>不复制大文件，只存 manifest + 引用</b>。
        </div>
      </div>
    </div>

    <!-- C4. 事后可验 -->
    <div class="card">
      <div class="card-h"><b>事后可验</b><span class="sub">任何人可用签字记录里的快照与哈希重算当前证据</span></div>
      <pre class="mono" style="background: #f8fafc; border: 1px solid var(--ah-border); border-radius: 8px; padding: 10px; margin: 0">accepthub verify {{ rows[0]?.id || 'SIG-xxxxxxxx' }}
→ 依据快照    signature.basis_json（服务端写死，不可改）
→ 候选版本    {{ candidate?.id || '—' }}（{{ candidate?.status || '未选' }}）
→ 审计链      python scripts/verify-audit.py --db data/accepthub.db → AUDIT CHAIN OK</pre>
    </div>
  </div>
</template>

<script setup>
// 白盒 WB-05：签字与「可放行结论」必须服务端化。
// 本页不再读 prefs.evidenceRate / mock kpi / mock.signatures，也不再本地 logAudit 造签字：
//   * 可放行 = GET /api/v1/signatures/precheck 的 signable（服务端逐条算）
//   * 历史签字 = GET /api/v1/signatures（服务端 signature 表）
//   * 点击签字 = POST /api/v1/signatures（服务端重算，422 时 fixes 逐条展示）
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, notify } from '@/stores/app'
import { session } from '@/auth/session'
import * as signatureApi from '@/api/signature'
import { loadWorkspace, workspace } from '@/stores/workspace'

const router = useRouter()
const go = (to) => {
  if (to) router.push(to)
}

// ---------------- 工具 ----------------
const short = (s, n = 4) => {
  const t = String(s || '')
  return t.length > 12 ? `${t.slice(0, n)}…${t.slice(-n)}` : t
}

/** 固定措辞：原来的签名声明原文（只用于展示，不参与判定） */
const fixedWording =
  '本人已审阅该证据包，就其中列明事项作出结论。系统提供证据与缺口清单，不替代专业判断。'

// ---------------- 项目 / 候选 ----------------
const project = computed(() => String(app.project || ''))
const candidates = computed(() => workspace.candidates.filter((c) => c.project === project.value))
const candidateId = ref('')
const candidate = computed(() => candidates.value.find((c) => c.id === candidateId.value) || null)

const state = reactive({
  offline: false,
  demoData: false,
  loading: false,
  signing: false,
  precheck: null,
  signatures: [],
  checkedAt: '',
  sourceLabel: '服务端',
})
const lastError = ref(null)

function ensureCandidate() {
  const list = candidates.value
  if (list.some((c) => c.id === candidateId.value)) return
  const pick = list.find((c) => c.status === '冻结') || list[0]
  candidateId.value = pick ? pick.id : ''
}

// ---------------- 取数：一切以服务端为准 ----------------
async function reload() {
  if (!project.value) {
    state.error = '没有项目上下文'
    return
  }
  state.loading = true
  lastError.value = null
  const listRes = await signatureApi.listSignatures({ project: project.value })
  state.demoData = workspace.source !== 'api'
  if (listRes.ok) {
    const { items } = signatureApi.listItems(listRes.data)
    state.signatures = items
  } else if (listRes.kind === 'network' || listRes.kind === 'timeout') {
    state.offline = true
    state.sourceLabel = '后端不可用（只读）'
    state.signatures = []
  }

  if (!candidateId.value) {
    state.precheck = null
    state.loading = false
    return
  }
  const pre = await signatureApi.precheck(project.value, candidateId.value)
  state.loading = false
  if (!pre.ok) {
    if (pre.kind === 'network' || pre.kind === 'timeout') {
      state.offline = true
      state.sourceLabel = '后端不可用（只读）'
      state.precheck = null
      return
    }
    state.offline = false
    state.precheck = null
    lastError.value = { error: pre.error, code: pre.code, fixes: pre.fixes }
    return
  }
  state.offline = false
  state.precheck = pre.data
  state.checkedAt = pre.data?.checked_at || ''
  state.sourceLabel = 'GET /api/v1/signatures/precheck'
  if (pre.data?.read_only) {
    // 甲方只读：能看条件，不能签字
  }
}

onMounted(async () => {
  if (workspace.source !== 'api') {
    try {
      await loadWorkspace()
    } catch {
      /* 失败时 workspace.source 仍是 local，页面会显示离线数据提示 */
    }
  }
  state.demoData = workspace.source !== 'api'
  ensureCandidate()
  await reload()
})

// 工作区（项目/候选）来自服务端时是异步替换的：候选列表一变，就重新挑一次候选并重算，
// 否则会拿着离线 seed 的候选 ID 去问服务端（页面会显示"候选不存在"）。
watch(
  () => candidates.value.map((c) => c.id).join(','),
  () => {
    state.demoData = workspace.source !== 'api'
    const list = candidates.value
    if (list.some((c) => c.id === candidateId.value)) return
    const pick = list.find((c) => c.status === '冻结') || list[0]
    candidateId.value = pick ? pick.id : ''
    reload()
  },
)

watch(project, () => {
  state.demoData = workspace.source !== 'api'
  ensureCandidate()
  reload()
})

// ---------------- 服务端条件 → 表格行 ----------------
const NAV = {
  candidate_frozen: { to: '/projects', action: '去冻结' },
  open_p0: { to: '/orders', action: '去处理' },
  submitted_unverified: { to: '/orders', action: '去复核' },
  evidence: { to: '/findings', action: '去补证据' },
  signer_not_reviewer: { to: '/intake', action: '去核对复核' },
}

const checks = computed(() =>
  (state.precheck?.items || []).map((it) => ({
    no: Number(it.no) || 0,
    key: it.key,
    title: it.title,
    desc: it.desc,
    value: it.value,
    threshold: it.threshold,
    ok: !!it.ok,
    sub: !it.ok && it.fix ? `修正：${it.fix}` : '',
    tone: it.ok ? { label: '通过', type: 'success' } : { label: '不通过', type: 'danger' },
    to: NAV[it.key]?.to || '',
    action: NAV[it.key]?.action || '查看',
  })),
)

const blockers = computed(() => checks.value.filter((c) => !c.ok))
const allPass = computed(() => !!state.precheck && state.precheck.signable === true)
const statusTag = computed(() => {
  if (state.offline) return '后端不可用'
  if (state.loading) return '校验中…'
  if (!state.precheck) return '等待服务端校验'
  if (allPass.value) return '前置校验通过'
  return `不可签字 · ${blockers.value.length} / ${checks.value.length} 项未通过`
})

const summaryText = computed(() => {
  if (state.offline) return '后端不可用：不能签字（本页只读，不允许本地模拟签字）'
  if (!candidate.value) return '没有候选版本：签字没有锚点（先在项目页登记并冻结候选）'
  if (!state.precheck) return '等待服务端准入校验结果…'
  const cand = `（候选 ${candidate.value.id} / ${candidate.value.version}）`
  if (allPass.value) {
    return `可以签字：服务端 ${checks.value.length} 项准入条件全部通过${cand}，检查时间 ${state.checkedAt || '—'}`
  }
  return `不可签字：服务端 ${blockers.value.length} / ${checks.value.length} 项未通过 —— ${blockers.value
    .map((c) => `第 ${c.no} 项「${c.title}」：${c.value}`)
    .join('；')}`
})

// ---------------- 按钮状态机 ----------------
const signable = computed(
  () =>
    allPass.value &&
    !state.offline &&
    !state.signing &&
    canWrite.value &&
    !isClient.value,
)

const signReason = computed(() => {
  if (state.offline) return '后端不可用：不能签字（服务端不响应时本页只读）'
  if (isClient.value) return '甲方只读：可以查看服务端条件，不能签字'
  if (!canWrite.value) return `当前角色（${session.user?.roleName || '未登录'}）只读：不能签字`
  if (!candidate.value) return '没有候选版本：先在项目页登记并冻结候选'
  if (!state.precheck) return '等待服务端准入校验结果'
  if (blockers.value.length) {
    const first = blockers.value[0]
    const rest = blockers.value.length > 1 ? `，另有 ${blockers.value.length - 1} 项未通过` : ''
    return `第一条阻塞：第 ${first.no} 项「${first.title}」— ${first.value}${rest}`
  }
  return `${checks.value.length} 项准入条件全部通过（服务端计算），可以签字`
})

const signTip = computed(() => {
  if (isClient.value) return '甲方账号只读：可以查看服务端条件，不能签字'
  if (state.offline) return '后端不可用：不能签字'
  if (!canWrite.value) return '当前角色没有签字权限'
  if (!blockers.value.length) return '点击填写签字声明/意见（必填 ≥ 6 字）'
  return blockers.value.map((c) => `${c.no}. ${c.title}：${c.value}`).join('；')
})

const candidateHint = computed(() =>
  candidate.value
    ? `签字对象：${candidate.value.id} / 版本 ${candidate.value.version}`
    : '没有冻结候选：签字没有锚点',
)

// ---------------- 历史签字（服务端行） ----------------
const rows = computed(() =>
  state.signatures.map((s) => {
    const b = s.basis || {}
    return {
      id: s.id,
      project: s.project || s.project_id || '',
      candidate: s.candidate || s.candidate_id || '',
      version: b.candidate_version || '—',
      sha: short(b.candidate_sha256 || '', 6) || '—',
      kindLabel: s.kind === 'reject' ? '拒签' : '接受',
      verdictLabel: s.verdict === 'fail' ? '不通过' : '通过',
      verdictType: s.verdict === 'fail' ? 'danger' : 'success',
      signerRole: s.signer_role || '—',
      note: s.note || '',
      signedAt: String(s.signed_at || '').replace('T', ' ').slice(0, 19),
      basisText: `P0 ${b.open_p0 ?? '—'} · 待复核 ${b.submitted_unverified ?? '—'} · 证据 ${b.evidence_total_candidate ?? '—'} · submit 缺失 ${b.submit_evidence_missing ?? '—'}`,
    }
  }),
)

const basisText = (key) => {
  const v = state.precheck?.basis?.[key]
  return v === undefined || v === null || v === '' ? '—' : String(v)
}

// ---------------- 签字：POST 由服务端重算 ----------------
async function doSign() {
  if (!signable.value) {
    ElMessage.warning(signReason.value)
    return
  }
  const cand = candidate.value
  let declaration = ''
  try {
    const { value } = await ElMessageBox.prompt(
      '签字声明/意见为必填项（至少 6 个字）。提交后由服务端重新计算准入条件，通过才写入 signature 表并追写审计链。',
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

  state.signing = true
  lastError.value = null
  const res = await signatureApi.createSignature({
    project: project.value,
    candidate: cand.id,
    kind: 'accept',
    verdict: 'pass',
    note: declaration,
  })
  state.signing = false

  if (!res.ok) {
    lastError.value = { error: res.error, code: res.code, fixes: res.fixes }
    if (res.kind === 'network' || res.kind === 'timeout') state.offline = true
    ElMessage.error(`${res.error}${res.code ? `（${res.code}）` : ''}`)
    // 422/409 后重拉服务端条件，保证页面上的"当前值"不是旧值
    await reload()
    return
  }

  ElMessage.success(`签字完成：${res.data?.id || ''}（已写入 signature 表并记入审计链）`)
  notify('签字完成', 'success', `${cand.id} · ${declaration}`, '/signatures')
  await reload()
}

function rowClass({ row }) {
  return row.ok ? '' : 'gate-row-bad'
}
</script>

<style scoped>
.offline-bar {
  margin-bottom: 10px;
}
.row.statusline {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-bottom: 6px;
}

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

.err-bar {
  margin-top: 8px;
}
.err-fix {
  font-size: 12.5px;
  line-height: 1.7;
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
