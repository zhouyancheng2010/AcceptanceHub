<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>测试资料与证据录入</b>
        <span class="sub">黑盒/白盒共用：用例、环境、执行记录、交接单、复核全部落服务端</span>
        <span class="right">
          <el-select v-model="candidate" placeholder="候选版本" size="small" style="width: 200px" :disabled="intake.offline">
            <el-option v-for="c in candidates" :key="c.id" :label="c.version + ' · ' + c.status" :value="c.id" />
          </el-select>
        </span>
      </div>

      <!-- 顶部状态条：项目 / 角色 / 后端 / 记录数 -->
      <div class="intake-status">
        <span class="is-item"><span class="is-k">项目</span><b>{{ projectId }}</b></span>
        <span class="is-item"><span class="is-k">角色</span><b>{{ roleText }}</b></span>
        <el-tag size="small" :type="intake.offline ? 'danger' : 'success'" effect="dark">
          后端：{{ intake.offline ? '离线' : '在线' }}
        </el-tag>
        <span class="is-item"><span class="is-k">记录数</span><b>{{ totalRecords }}</b></span>
        <span class="spacer"></span>
        <el-button size="small" text :loading="intake.loading" @click="refresh(true)">刷新</el-button>
      </div>

      <el-alert
        v-if="intake.offline"
        type="error" :closable="false" show-icon style="margin-bottom: 10px"
        title="后端离线：当前为只读，所有提交按钮已禁用"
        :description="intake.error || OFFLINE_NOTICE"
      />
      <el-alert
        v-else-if="intake.error"
        type="warning" :closable="false" show-icon style="margin-bottom: 10px"
        title="部分资料加载失败" :description="intake.error"
      />
      <el-alert
        v-if="!candidate"
        type="warning" :closable="false" show-icon style="margin-bottom: 10px"
        title="先选候选版本：交接单/执行记录必须有版本锚点（防止旧报告冒充新版本）"
      />

      <div class="grid g4" style="margin-bottom: 12px">
        <div class="kpi"><div class="k">用例</div><div class="v">{{ stats.cases }}</div><div class="hint">负向 {{ stats.neg }}（{{ stats.negRate }}%）</div></div>
        <div class="kpi"><div class="k">环境</div><div class="v">{{ stats.envs }}</div><div class="hint">OS / 浏览器 / 版本</div></div>
        <div class="kpi"><div class="k">交接单</div><div class="v">{{ stats.handovers }}</div><div class="hint">已确认 {{ stats.acked }}</div></div>
        <div class="kpi"><div class="k">执行记录</div><div class="v">{{ stats.runs }}</div><div class="hint">每次跑批一条</div></div>
        <div class="kpi"><div class="k">复核记录</div><div class="v">{{ stats.reviews }}</div><div class="hint">仅「一致」可用于门禁</div></div>
        <div class="kpi"><div class="k">覆盖对象</div><div class="v">{{ stats.covered }}</div><div class="hint">用例关联对象去重数</div></div>
      </div>

      <el-tabs v-model="tab">
        <el-tab-pane label="① 用例清单" name="cases">
          <el-form :inline="true" size="small" class="intake-form">
            <el-form-item label="用例ID">
              <el-input v-model="cf.id" :disabled="!canSubmit" placeholder="TC-ENG-0001" style="width: 140px" />
            </el-form-item>
            <el-form-item label="用例名称">
              <el-input v-model="cf.name" :disabled="!canSubmit" placeholder="列表筛选后分页" style="width: 210px" />
            </el-form-item>
            <el-form-item label="关联对象">
              <el-input v-model="cf.target" :disabled="!canSubmit" placeholder="AP-T-01-1 / /api/v1/health" style="width: 200px" />
            </el-form-item>
            <el-form-item label="类型">
              <el-select v-model="cf.type" :disabled="!canSubmit" style="width: 100px">
                <el-option label="正向" value="正向" />
                <el-option label="负向" value="负向" />
                <el-option label="边界" value="边界" />
                <el-option label="接口" value="接口" />
              </el-select>
            </el-form-item>
            <el-form-item label="步骤">
              <el-input v-model="cf.steps" :disabled="!canSubmit" placeholder="筛选→翻页" style="width: 190px" />
            </el-form-item>
            <el-form-item label="预期">
              <el-input v-model="cf.expect" :disabled="!canSubmit" placeholder="总数与页码一致" style="width: 190px" />
            </el-form-item>
            <el-form-item>
              <el-button type="primary" :disabled="!canSubmit" :loading="busy.case" @click="submitCase">新增用例</el-button>
            </el-form-item>
          </el-form>

          <div class="row" style="margin-bottom: 10px; flex-wrap: wrap">
            <el-button size="small" @click="downloadCaseTpl">下载模板</el-button>
            <input type="file" accept=".csv" @change="onCaseFile" :disabled="!canSubmit || intake.offline" />
            <span class="spacer"></span>
            <span class="hint">CSV 列：用例ID,用例名称,关联验收点,类型,步骤,预期（单批 ≤1000 条）</span>
          </div>

          <el-table :data="intake.cases" size="small" max-height="360">
            <el-table-column prop="id" label="用例ID" width="120" class-name="mono" />
            <el-table-column prop="name" label="用例" min-width="200" show-overflow-tooltip />
            <el-table-column prop="target" label="关联对象" width="140" />
            <el-table-column label="类型" width="80">
              <template #default="{ row }">
                <el-tag size="small" :type="String(row.type).includes('负向') ? 'warning' : 'success'" effect="plain">{{ row.type }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="expect" label="预期" min-width="180" show-overflow-tooltip />
            <el-table-column label="候选版本" width="100">
              <template #default="{ row }">{{ candidateText(row.candidate) }}</template>
            </el-table-column>
            <el-table-column prop="at" label="入库时间" width="180" show-overflow-tooltip />
          </el-table>
          <EmptyState v-if="!(intake.cases || []).length" title="还没有用例" desc="先新增或导入用例清单，否则执行记录没有依据" />
          <div v-if="intake.casesCursor" class="load-more">
            <el-button size="small" :disabled="intake.offline" :loading="intake.loading" @click="moreCases">加载更多用例</el-button>
          </div>
        </el-tab-pane>

        <el-tab-pane label="② 环境与账号" name="env">
          <el-form label-width="110px" size="default" style="max-width: 720px">
            <el-form-item label="环境名称"><el-input v-model="env.name" :disabled="!canSubmit" placeholder="如 Win11+Chrome / 内网 NAS" /></el-form-item>
            <el-form-item label="OS / 版本"><el-input v-model="env.os" :disabled="!canSubmit" placeholder="如 Windows 11 23H2" /></el-form-item>
            <el-form-item label="浏览器 / 版本"><el-input v-model="env.browser" :disabled="!canSubmit" placeholder="如 Chrome 131" /></el-form-item>
            <el-form-item label="被测版本"><el-input v-model="env.build" :disabled="!canSubmit" :placeholder="candidateVersion || '候选版本号'" /></el-form-item>
            <el-form-item label="账号说明">
              <el-input v-model="env.account" :disabled="!canSubmit" placeholder="只写账号用途与数量，禁止写明文口令" />
            </el-form-item>
            <el-form-item>
              <el-button type="primary" size="small" :disabled="!canSubmit" :loading="busy.env" @click="saveEnv">登记环境</el-button>
              <span class="hint" style="margin-left: 10px">环境名称必填；登记后立即写服务端</span>
            </el-form-item>
          </el-form>
          <el-table :data="intake.envs" size="small">
            <el-table-column prop="id" label="环境ID" width="130" class-name="mono" />
            <el-table-column prop="name" label="环境" width="160" />
            <el-table-column prop="os" label="OS" width="150" />
            <el-table-column prop="browser" label="浏览器" width="140" />
            <el-table-column prop="build" label="被测版本" width="110" />
            <el-table-column prop="account" label="账号说明" min-width="180" />
            <el-table-column prop="at" label="登记时间" width="180" show-overflow-tooltip />
          </el-table>
          <EmptyState v-if="!(intake.envs || []).length" title="还没有环境" desc="执行记录要挂环境，先把 OS/浏览器/构建号登记进来" />
        </el-tab-pane>

        <el-tab-pane label="③ 执行证据" name="evidence">
          <el-alert
            type="info" :closable="false" show-icon
            title="证据上传已接入服务端，请在缺口/工单处上传"
            description="证据由证据上传模块在「缺口账本 / 工单工作台」处上传，服务端复算 SHA256 并以服务端结果为准。本页不再提供上传入口，避免两条链路重复入账。"
          />
          <div class="hint" style="margin-top: 12px; line-height: 1.8">
            本页只负责把已入账的 evidence_id 挂到执行记录（「⑤ 执行记录 → 挂证据」）。
            证据文件、哈希复算、幂等与下载都走服务端证据接口。
          </div>
        </el-tab-pane>

        <el-tab-pane label="④ 交接单（开发AI → 黑盒/白盒）" name="handover">
          <el-form label-width="120px" size="default">
            <el-form-item label="接收方">
              <el-checkbox-group v-model="ho.to" :disabled="!canSubmit">
                <el-checkbox value="黑盒" label="黑盒">黑盒（功能/UI/接口）</el-checkbox>
                <el-checkbox value="白盒" label="白盒">白盒（单测/契约/扫描）</el-checkbox>
              </el-checkbox-group>
            </el-form-item>
            <el-form-item label="被测包 SHA256">
              <el-input v-model="ho.sha" :disabled="!canSubmit" placeholder="安装包/构建产物的 SHA256（没有它说不清测的是哪个包）" />
            </el-form-item>
            <el-form-item label="构建产物/入口">
              <el-input v-model="ho.artifacts" :disabled="!canSubmit" type="textarea" :rows="2" placeholder="如：setup-1.0.1.exe / http://10.0.0.8:8080 / docker tar 路径" />
            </el-form-item>
            <el-form-item label="测试环境">
              <el-input v-model="ho.env" :disabled="!canSubmit" placeholder="如 Win11 + Chrome 131 + NAS 内网" />
            </el-form-item>
            <el-form-item label="账号说明">
              <el-input v-model="ho.accounts" :disabled="!canSubmit" placeholder="账号用途与数量（禁止写明文口令）" />
            </el-form-item>
            <el-form-item label="已知问题">
              <el-input v-model="ho.knownIssues" :disabled="!canSubmit" type="textarea" :rows="2" placeholder="开发已知的缺陷，避免对方重复报" />
            </el-form-item>
            <el-form-item label="不可测项">
              <el-input v-model="ho.untestable" :disabled="!canSubmit" type="textarea" :rows="2" :placeholder="boundary.cannot.join('；') || '如：无源码，代码级覆盖率不可测'" />
            </el-form-item>
            <el-form-item label="联系人"><el-input v-model="ho.contact" :disabled="!canSubmit" placeholder="开发负责人 + 联系方式" /></el-form-item>
            <el-form-item>
              <el-button type="primary" size="small" :disabled="!canSubmit" :loading="busy.ho" @click="submitHo">发出交接</el-button>
              <span class="hint" style="margin-left: 10px">服务端校验：候选版本 + SHA256 + 接收方 + 产物 + 环境</span>
            </el-form-item>
          </el-form>

          <el-table :data="intake.handovers" size="small" max-height="360">
            <el-table-column prop="id" label="交接单" width="130" class-name="mono" />
            <el-table-column label="候选版本" width="100">
              <template #default="{ row }">{{ candidateText(row.candidate) }}</template>
            </el-table-column>
            <el-table-column label="SHA256" width="150">
              <template #default="{ row }"><span class="mono" style="font-size: 11.5px">{{ String(row.sha || '').slice(0, 14) }}…</span></template>
            </el-table-column>
            <el-table-column label="接收方" width="120">
              <template #default="{ row }">
                <el-tag v-for="t in row.to" :key="t" size="small" effect="plain" style="margin-right: 4px">{{ t }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column label="状态" width="150">
              <template #default="{ row }">
                <el-tag size="small" :type="row.ack ? 'success' : 'warning'" effect="plain">
                  {{ row.ack ? '已确认 · ' + row.ackBy : '待对方确认' }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="at" label="发出时间" width="180" show-overflow-tooltip />
            <el-table-column label="操作" width="110" v-if="canSubmit">
              <template #default="{ row }">
                <el-button v-if="!row.ack" size="small" text type="primary" :loading="busy.ack === row.id" @click="confirmHo(row)">确认接收</el-button>
                <span v-else class="muted" style="font-size: 12px">{{ row.ackAt }}</span>
              </template>
            </el-table-column>
          </el-table>
          <EmptyState v-if="!(intake.handovers || []).length" title="还没有交接单" desc="开发AI交付前应先发一张交接单，写清包、环境、已知问题与不可测项" />
        </el-tab-pane>

        <el-tab-pane label="⑤ 执行记录" name="run">
          <el-form label-width="120px" size="default">
            <el-form-item label="执行人"><el-input v-model="run.executor" :disabled="!canSubmit" placeholder="黑盒AI / 白盒AI / 张工" /></el-form-item>
            <el-form-item label="环境">
              <el-select v-model="run.env" :disabled="!canSubmit" clearable placeholder="选已登记环境" style="width: 100%">
                <el-option v-for="e in intake.envs" :key="e.id || e.name" :label="e.name + ' · ' + e.os" :value="e.name" />
              </el-select>
            </el-form-item>
            <el-form-item label="执行用例">
              <el-select v-model="run.caseIds" :disabled="!canSubmit" multiple filterable placeholder="选本次执行的用例" style="width: 100%">
                <el-option v-for="c in intake.cases" :key="c.id" :label="c.id + ' · ' + c.name" :value="c.id" />
              </el-select>
            </el-form-item>
            <el-form-item label="挂证据">
              <el-select v-model="run.evidenceIds" :disabled="!canSubmit" multiple filterable allow-create default-first-option placeholder="选已入账证据，或直接输入 evidence_id" style="width: 100%">
                <el-option v-for="e in intake.evidences" :key="e.id" :label="e.id + ' → ' + e.target" :value="e.id" />
              </el-select>
              <div class="hint">证据在缺口/工单处上传；这里填服务端返回的 evidence_id。</div>
            </el-form-item>
            <el-form-item label="结果分布">
              <div class="row" style="gap: 10px">
                <el-input-number v-model="run.passed" :disabled="!canSubmit" :min="0" size="small" controls-position="right" style="width: 110px" />
                <span class="hint">通过</span>
                <el-input-number v-model="run.failed" :disabled="!canSubmit" :min="0" size="small" controls-position="right" style="width: 110px" />
                <span class="hint">失败</span>
                <el-input-number v-model="run.blocked" :disabled="!canSubmit" :min="0" size="small" controls-position="right" style="width: 110px" />
                <span class="hint">阻塞</span>
              </div>
            </el-form-item>
            <el-form-item label="说明"><el-input v-model="run.note" :disabled="!canSubmit" type="textarea" :rows="2" /></el-form-item>
            <el-form-item>
              <el-button type="primary" size="small" :disabled="!canSubmit" :loading="busy.run" @click="submitRun">记录一次执行</el-button>
              <span class="hint" style="margin-left: 10px">服务端校验：通过+失败+阻塞 == 用例数，且 evidence_ids 非空</span>
            </el-form-item>
          </el-form>

          <el-table :data="intake.runs" size="small" max-height="360">
            <el-table-column prop="id" label="记录" width="130" class-name="mono" />
            <el-table-column label="候选版本" width="100">
              <template #default="{ row }">{{ candidateText(row.candidate) }}</template>
            </el-table-column>
            <el-table-column prop="executor" label="执行人" width="100" />
            <el-table-column label="用例/证据" width="110">
              <template #default="{ row }">{{ (row.caseIds || []).length }} / {{ (row.evidenceIds || []).length }}</template>
            </el-table-column>
            <el-table-column label="通过/失败/阻塞" width="130">
              <template #default="{ row }">
                <span style="color: #16a34a">{{ row.passed }}</span> /
                <span style="color: #dc2626">{{ row.failed }}</span> /
                <span style="color: #d97706">{{ row.blocked }}</span>
              </template>
            </el-table-column>
            <el-table-column prop="at" label="时间" width="180" show-overflow-tooltip />
            <el-table-column prop="note" label="说明" min-width="180" show-overflow-tooltip />
          </el-table>
          <EmptyState v-if="!(intake.runs || []).length" title="还没有执行记录" desc="每次跑批都要留一条记录：谁、何时、对哪个版本、跑了哪些用例、挂了哪些证据" />
          <div v-if="intake.runsCursor" class="load-more">
            <el-button size="small" :disabled="intake.offline" :loading="intake.loading" @click="moreRuns">加载更多执行记录</el-button>
          </div>
        </el-tab-pane>

        <el-tab-pane label="⑥ 复核记录" name="review">
          <el-alert type="info" :closable="false" show-icon style="margin-bottom: 10px"
            title="独立性不靠人数：复核者只要 ≠ 提交者，且结论有可复算证据即可（脚本 / 另一个 AI / 外部顾问 / 你按清单核对）" />
          <el-form label-width="120px" size="default">
            <el-form-item label="被复核对象">
              <el-input v-model="rv.subject" :disabled="!canSubmit" placeholder="缺口ID / 派单项ID / 报告编号，如 F-0004 或 DSP-017" />
            </el-form-item>
            <el-form-item label="提交者">
              <el-input v-model="rv.author" :disabled="!canSubmit" placeholder="谁做的结论（如 开发AI / 黑盒AI）" />
            </el-form-item>
            <el-form-item label="复核者">
              <el-input v-model="rv.reviewer" :disabled="!canSubmit" placeholder="如 独立复核AI-2 / verify-audit.py / 外部顾问" />
            </el-form-item>
            <el-form-item label="复核方式">
              <el-radio-group v-model="rv.method" :disabled="!canSubmit">
                <el-radio-button value="脚本">脚本</el-radio-button>
                <el-radio-button value="独立AI">独立AI</el-radio-button>
                <el-radio-button value="人工">人工</el-radio-button>
              </el-radio-group>
            </el-form-item>
            <el-form-item label="可复算证据">
              <el-input v-model="rv.evidence" :disabled="!canSubmit" type="textarea" :rows="2"
                placeholder="命令输出 / 哈希 / 行数 / 响应码 / 截图路径（能被人复算的东西）" />
            </el-form-item>
            <el-form-item label="结论">
              <el-radio-group v-model="rv.verdict" :disabled="!canSubmit">
                <el-radio-button value="一致">一致</el-radio-button>
                <el-radio-button value="不一致">不一致</el-radio-button>
                <el-radio-button value="无法判定">无法判定</el-radio-button>
              </el-radio-group>
            </el-form-item>
            <el-form-item>
              <el-button type="primary" size="small" :disabled="!canSubmit" :loading="busy.rev" @click="submitRev">记录复核</el-button>
              <span class="hint" style="margin-left: 10px">复核者 = 提交者由服务端拒绝（422），页面展示 error 与 fixes[0]</span>
            </el-form-item>
          </el-form>

          <el-table :data="intake.reviews || []" size="small" max-height="360">
            <el-table-column prop="id" label="记录" width="130" class-name="mono" />
            <el-table-column prop="subject" label="对象" width="110" />
            <el-table-column prop="author" label="提交者" width="100" />
            <el-table-column prop="reviewer" label="复核者" width="130" />
            <el-table-column prop="method" label="方式" width="80" />
            <el-table-column label="结论" width="90">
              <template #default="{ row }">
                <el-tag size="small" :type="row.verdict === '一致' ? 'success' : row.verdict === '不一致' ? 'danger' : 'info'" effect="plain">
                  {{ row.verdict }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="evidence" label="可复算证据" min-width="240" show-overflow-tooltip />
            <el-table-column prop="at" label="时间" width="180" show-overflow-tooltip />
          </el-table>
          <EmptyState v-if="!(intake.reviews || []).length" title="还没有复核记录" desc="没有复核记录的签字，等于自己说自己通过" />
        </el-tab-pane>
      </el-tabs>
    </div>

    <div class="card">
      <div class="card-h"><b>缺口提示</b><span class="sub">不装作完整</span></div>
      <el-table :data="gaps" size="small">
        <el-table-column prop="k" label="项" width="220" />
        <el-table-column prop="v" label="现状" min-width="380" />
      </el-table>
    </div>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { ElMessage } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import { canWrite, effectiveRole, logAudit, notify } from '@/stores/app'
import { roleLabel, session } from '@/auth/session'
import { capabilityBoundary, workspace } from '@/stores/workspace'
import { toCsv, parseCsv, downloadText } from '@/utils/csv'
import {
  OFFLINE_NOTICE,
  ackHandover,
  addCase,
  addCases,
  addEnv,
  addHandover,
  addReview,
  addRun,
  intake,
  intakeStats,
  loadAll,
  loadMore,
} from '@/stores/intake'

const props = defineProps({
  // App.vue 通过 <router-view :project="project"> 传入；直接访问时默认 ENG
  project: { type: String, default: 'ENG' },
})

const projectId = computed(() => String(props.project || 'ENG').trim() || 'ENG')
const tab = ref('cases')
const stats = intakeStats

const candidates = computed(() =>
  (workspace.candidates || []).filter((c) => !c.project || c.project === projectId.value),
)
const candidate = ref('')

function ensureCandidate() {
  if (candidate.value && candidates.value.some((c) => c.id === candidate.value)) return
  candidate.value = candidates.value[0]?.id || ''
}

const candidateVersion = computed(
  () => candidates.value.find((c) => c.id === candidate.value)?.version || '',
)
function candidateText(v) {
  if (!v) return '—'
  const c = workspace.candidates.find((x) => x.id === v)
  return c ? c.version : v
}

const roleText = computed(() => roleLabel(effectiveRole.value) || '—')
const totalRecords = computed(
  () => intake.cases.length + intake.envs.length + intake.runs.length + intake.handovers.length + intake.reviews.length,
)

/** 页面写权限：角色允许写且后端在线（离线一律只读） */
const canSubmit = computed(() => canWrite.value && !intake.offline)

const busy = reactive({ case: false, env: false, ho: false, run: false, rev: false, ack: '' })

const cf = reactive({ id: '', name: '', target: '', type: '正向', steps: '', expect: '' })
const env = reactive({ name: '', os: '', browser: '', build: '', account: '' })
const ho = reactive({
  to: ['黑盒', '白盒'],
  sha: '', artifacts: '', env: '', accounts: '', knownIssues: '', untestable: '', contact: '',
})
const run = reactive({
  executor: '', env: '', caseIds: [], evidenceIds: [], passed: 0, failed: 0, blocked: 0, note: '',
})
const rv = reactive({ subject: '', author: '', reviewer: '', method: '脚本', evidence: '', verdict: '一致' })

const boundary = computed(() => {
  const cand = candidates.value.find((c) => c.id === candidate.value)
  const pj = workspace.projects.find((x) => x.id === (cand?.project || projectId.value))
  return capabilityBoundary(pj || { accessModes: [] })
})

/** 失败展示：error + fixes[0] 必须同时出现，方便照修 */
function showFail(r, prefix = '提交失败') {
  const error = r?.error || '请求失败'
  const fix = (r?.fixes || [])[0] || ''
  ElMessage.error({
    message: `${prefix}：${error}${fix ? '；修正：' + fix : ''}`,
    duration: 6000,
    showClose: true,
  })
  return error
}

function readonlyHint() {
  if (intake.offline) {
    ElMessage.warning('后端离线：当前为只读，提交按钮已禁用')
    return true
  }
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不能修改测试资料')
    return true
  }
  return false
}

async function refresh(showOk = false) {
  const r = await loadAll(projectId.value)
  if (r.offline) {
    ElMessage.error(r.error || OFFLINE_NOTICE)
    return r
  }
  if (!r.ok) ElMessage.warning(r.error || '部分资料加载失败')
  else if (showOk) ElMessage.success('已刷新')
  return r
}

onMounted(async () => {
  ensureCandidate()
  await loadAll(projectId.value)
})

watch(projectId, async () => {
  ensureCandidate()
  await loadAll(projectId.value)
})

async function submitCase() {
  if (readonlyHint()) return
  busy.case = true
  try {
    const r = await addCase({ ...cf }, candidate.value, projectId.value)
    if (!r.ok) return showFail(r, '新增用例失败')
    logAudit('新增用例', r.record.id, `${r.record.name} · ${r.record.target}`)
    notify('用例已保存', 'success', `${r.record.id} · ${r.record.name}`, '/intake')
    ElMessage.success(`用例已保存：${r.record.id}`)
    Object.assign(cf, { id: '', name: '', target: '', type: '正向', steps: '', expect: '' })
    await refresh(false)
  } finally {
    busy.case = false
  }
}

function downloadCaseTpl() {
  const tpl = toCsv(
    [
      { 用例ID: 'TC-T-01', 用例名称: '列表筛选后分页', 关联验收点: 'AP-T-01-1', 类型: '正向', 步骤: '筛选→翻页', 预期: '总数与页码一致' },
      { 用例ID: 'TC-T-02', 用例名称: '无权限访问列表', 关联验收点: 'AP-T-01-1', 类型: '负向', 步骤: '普通角色访问管理接口', 预期: '403 且不返回数据' },
    ],
    [
      { key: '用例ID', label: '用例ID' }, { key: '用例名称', label: '用例名称' },
      { key: '关联验收点', label: '关联验收点' }, { key: '类型', label: '类型' },
      { key: '步骤', label: '步骤' }, { key: '预期', label: '预期' },
    ],
  )
  downloadText(tpl, '用例清单_模板.csv')
}

async function onCaseFile(e) {
  const f = e.target.files?.[0]
  e.target.value = ''
  if (!f) return
  if (readonlyHint()) return
  busy.case = true
  try {
    const rows = parseCsv(await f.text())
    const r = await addCases(rows, candidate.value, projectId.value)
    if (!r.ok) return showFail(r, '批量导入失败')
    if (r.added > 0) {
      logAudit('导入用例清单', `${r.added} 条`, `跳过 ${r.skipped} 条（重复或缺字段）`)
      notify('用例清单已导入', 'success', `${r.added} 条`, '/intake')
      ElMessage.success(`已导入 ${r.added} 条，跳过 ${r.skipped} 条`)
    } else {
      ElMessage.warning(`没有导入任何用例（跳过 ${r.skipped} 条：重复或缺字段）`)
    }
    await refresh(false)
  } finally {
    busy.case = false
  }
}

async function saveEnv() {
  if (readonlyHint()) return
  if (!env.name.trim()) return ElMessage.warning('请填写环境名称')
  busy.env = true
  try {
    const r = await addEnv({ ...env, build: env.build || candidateVersion.value }, projectId.value)
    if (!r.ok) return showFail(r, '登记环境失败')
    logAudit('登记测试环境', r.record.name, `${r.record.os} / ${r.record.browser}`)
    Object.assign(env, { name: '', os: '', browser: '', build: '', account: '' })
    ElMessage.success('环境已登记')
    await refresh(false)
  } finally {
    busy.env = false
  }
}

async function submitHo() {
  if (readonlyHint()) return
  busy.ho = true
  try {
    const r = await addHandover({ candidate: candidate.value, ...ho }, projectId.value)
    if (!r.ok) return showFail(r, '发出交接单失败')
    logAudit('发出交接单', r.record.id, `${r.record.to.join('+')} · SHA ${r.record.sha.slice(0, 12)}…`)
    notify('交接单已发出', 'success', `${r.record.id} → ${r.record.to.join('+')}`, '/intake')
    Object.assign(ho, { sha: '', artifacts: '', env: '', accounts: '', knownIssues: '', untestable: '', contact: '' })
    ElMessage.success('已发出，等待对方确认接收')
    await refresh(false)
  } finally {
    busy.ho = false
  }
}

async function confirmHo(row) {
  if (readonlyHint()) return
  busy.ack = row.id
  try {
    const r = await ackHandover(row.id, session.user?.name || '接收方', projectId.value)
    if (!r.ok) return showFail(r, '确认接收失败')
    logAudit('确认接收交接单', row.id, (row.to || []).join('+'))
    ElMessage.success('已确认接收')
    await refresh(false)
  } finally {
    busy.ack = ''
  }
}

async function submitRun() {
  if (readonlyHint()) return
  busy.run = true
  try {
    const r = await addRun({ candidate: candidate.value, ...run }, projectId.value)
    if (!r.ok) return showFail(r, '记录执行失败')
    logAudit('记录执行', r.record.id, `${r.record.passed}通过/${r.record.failed}失败/${r.record.blocked}阻塞`)
    notify('执行记录已保存', 'success', `${r.record.id}`, '/intake')
    Object.assign(run, { executor: '', env: '', caseIds: [], evidenceIds: [], passed: 0, failed: 0, blocked: 0, note: '' })
    ElMessage.success('已记录')
    await refresh(false)
  } finally {
    busy.run = false
  }
}

async function submitRev() {
  if (readonlyHint()) return
  busy.rev = true
  try {
    const r = await addReview({ ...rv, candidate: candidate.value }, projectId.value)
    if (!r.ok) return showFail(r, '记录复核失败')
    logAudit('记录独立复核', r.record.id, `${r.record.subject} · 复核者 ${r.record.reviewer}`)
    notify('复核记录已保存', 'success', `${r.record.id} · ${r.record.verdict}`, '/intake')
    Object.assign(rv, { subject: '', author: '', reviewer: '', method: '脚本', evidence: '', verdict: '一致' })
    ElMessage.success('已记录')
    await refresh(false)
  } finally {
    busy.rev = false
  }
}

async function moreCases() {
  const r = await loadMore('cases', projectId.value)
  if (!r.ok) showFail(r, '加载更多用例失败')
}

async function moreRuns() {
  const r = await loadMore('runs', projectId.value)
  if (!r.ok) showFail(r, '加载更多执行记录失败')
}

const gaps = computed(() => ([
  { k: '用例与派单未打通', v: '派单项列表存在，但用例没有强制关联到 DSP 编号（当前允许手填验收点，服务端 target 必填）' },
  { k: '白盒报告专用字段', v: '单测/覆盖率/扫描报告还没有「工具名 + 阈值 + 结果」结构，目前按普通证据文件入账' },
  { k: '证据列表未接入本页', v: '证据由证据链路在缺口/工单处上传；本页只把 evidence_id 挂到执行记录，不重复实现上传' },
  { k: '删除/作废', v: '服务端审计 append-only，未提供删除接口；页面不提供删除按钮，避免假装能删' },
]))
</script>

<style scoped>
.intake-status {
  display: flex;
  align-items: center;
  gap: 12px;
  flex-wrap: wrap;
  margin-bottom: 12px;
  padding: 8px 12px;
  border: 1px solid var(--ah-border, #e5e7eb);
  border-radius: 8px;
  background: #f8fafc;
  font-size: 12.5px;
}
.intake-status .is-item { display: inline-flex; align-items: center; gap: 6px; }
.intake-status .is-k { color: #64748b; }
.intake-status b { font-weight: 600; color: #0f172a; }
.intake-form :deep(.el-form-item) { margin-bottom: 8px; }
.load-more { margin-top: 10px; text-align: center; }
</style>
