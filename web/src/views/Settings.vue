<template>
  <div>
    <div class="grid g2" style="grid-template-columns: 1.2fr 1fr">
      <div class="card">
        <div class="card-h"><b>角色权限矩阵</b><span class="sub">对象级；字段级见「三方提交」</span></div>
        <el-table :data="perms" size="small">
          <el-table-column prop="obj" label="对象" width="130" />
          <el-table-column label="开发" width="70" align="center"><template #default="{ row }">{{ row.dev }}</template></el-table-column>
          <el-table-column label="白盒" width="70" align="center"><template #default="{ row }">{{ row.wb }}</template></el-table-column>
          <el-table-column label="黑盒" width="70" align="center"><template #default="{ row }">{{ row.bb }}</template></el-table-column>
          <el-table-column label="验收方" width="80" align="center"><template #default="{ row }">{{ row.qs }}</template></el-table-column>
          <el-table-column label="探测器" width="80" align="center"><template #default="{ row }">{{ row.probe }}</template></el-table-column>
        </el-table>
      </div>

      <div class="card">
        <div class="card-h"><b>运行模式</b><span class="sub">单人模式是合规底线，不是偷懒</span></div>
        <el-form label-width="120px" size="small">
          <el-form-item label="单人模式"><el-switch v-model="single" :disabled="!canWrite" /></el-form-item>
          <el-form-item label="延迟复核"><el-input-number v-model="hours" :min="1" :max="168" :disabled="!canWrite" /> 小时</el-form-item>
          <el-form-item label="外部复核人"><el-input placeholder="可选：只读 + 驳回权" /></el-form-item>
          <el-form-item label="AI 参与"><el-switch v-model="llm" :disabled="!canWrite" /></el-form-item>
          <el-form-item label="数据出境"><el-switch v-model="egress" :disabled="!canWrite" /></el-form-item>
        </el-form>
        <el-alert type="warning" :closable="false" show-icon style="margin-top: 6px"
          title="单人模式下，报告首页必须标注「豁免未经第二人确认」。" />
      </div>
    </div>

    <div class="card" style="margin-top: 12px">
      <div class="card-h">
        <b>门槛与阈值（可配置）</b>
        <span class="sub">不同客户 / 合同要求不同；改动即时保存，签字页与批量导出按此判定</span>
        <span class="right">
          <el-tag size="small" :type="isClient ? 'warning' : 'info'" effect="plain">
            {{ isClient ? '甲方只读 · 不可修改' : '可修改 · 即时保存' }}
          </el-tag>
        </span>
      </div>

      <el-alert
        v-if="isClient"
        type="info" :closable="false" show-icon style="margin-bottom: 10px"
        title="甲方只读：门槛由乙方（验收方）设定，甲方只能查看当前生效值，不能修改。"
      />

      <div class="grid g2" style="align-items: start">
        <el-form label-width="150px" size="small">
          <el-form-item label="证据完整率门槛">
            <div style="width: 100%">
              <div class="thr-line">
                <el-slider
                  v-model="prefs.evidenceRate"
                  :min="80" :max="100" :step="1"
                  :disabled="isClient"
                  :show-tooltip="false"
                  style="flex: 1"
                  @change="saveThreshold('evidenceRate')"
                />
                <span class="thr-val mono">{{ prefs.evidenceRate }}%</span>
              </div>
              <div class="hint">签字前置门槛（80–100%）。低于该值不可签字；报告与对比表同口径。</div>
            </div>
          </el-form-item>
          <el-form-item label="P0 上限">
            <div style="width: 100%">
              <div class="thr-line">
                <el-input-number
                  v-model="prefs.p0Cap"
                  :min="5" :max="50" :step="1"
                  :disabled="isClient"
                  @change="saveThreshold('p0Cap')"
                />
                <span class="thr-unit">条 / 单项目</span>
              </div>
              <div class="hint">P0 数量上限（5–50）。<b>超出只提示，不强制降级</b>，也不自动改结论。</div>
            </div>
          </el-form-item>
        </el-form>

        <el-form label-width="150px" size="small">
          <el-form-item label="豁免到期预警">
            <div style="width: 100%">
              <div class="thr-line">
                <el-input-number
                  v-model="prefs.waiverWarnDays"
                  :min="5" :max="90" :step="1"
                  :disabled="isClient"
                  @change="saveThreshold('waiverWarnDays')"
                />
                <span class="thr-unit">天</span>
              </div>
              <div class="hint">剩余天数 ≤ 该值视为到期预警（5–90）；签字页据此判定「无到期豁免」。</div>
            </div>
          </el-form-item>
          <el-form-item label="闲置登出">
            <div style="width: 100%">
              <div class="thr-line">
                <el-input-number
                  v-model="prefs.idleMinutes"
                  :min="5" :max="120" :step="5"
                  :disabled="isClient"
                  @change="saveThreshold('idleMinutes')"
                />
                <span class="thr-unit">分钟</span>
              </div>
              <div class="hint">轮询 / 闲置登出分钟（5–120）。本演示仅保存偏好，会话超时逻辑未接后端。</div>
            </div>
          </el-form-item>
        </el-form>
      </div>

      <div class="row" style="gap: 10px; margin-top: 2px">
        <el-button size="small" :disabled="isClient" @click="restoreDefaults">恢复默认</el-button>
        <span class="hint">默认：证据完整率 95% · P0 上限 15 · 豁免预警 30 天 · 闲置登出 30 分钟</span>
      </div>
    </div>

    <div class="card" style="margin-top: 12px">
      <div class="card-h">
        <b>配额与用量</b>
        <span class="sub">服务端实时聚合；防止单个租户跑满整台机器</span>
        <span class="right">
          <el-tag size="small" :type="quota.offline ? 'danger' : 'info'" effect="plain">
            {{ quota.offline ? '离线 · 只读' : (isAdminUser ? '平台管理员 · 可修改' : '只读') }}
          </el-tag>
        </span>
      </div>

      <el-alert
        v-if="quota.offline"
        type="warning" :closable="false" show-icon style="margin-bottom: 10px"
        title="后端不可用：配额只读，不展示伪造数据；恢复后刷新即可。"
      />
      <el-alert
        v-else-if="quota.error"
        type="error" :closable="false" show-icon style="margin-bottom: 10px"
        :title="withFix(quota.error, quota.fixes)"
      />

      <el-skeleton v-if="quota.loading" :rows="4" animated />
      <template v-else>
        <div class="quota-rows">
          <div v-for="m in quota.metrics" :key="m.metric" class="quota-row">
            <div class="quota-name">
              <b>{{ m.label }}</b>
              <span class="mono quota-metric">{{ m.metric }}</span>
            </div>
            <el-progress
              class="quota-bar"
              :percentage="percentOf(m)"
              :color="quotaColor(m)"
              :show-text="false"
              :stroke-width="10"
            />
            <div class="quota-nums mono">
              {{ fmtNum(m.used) }} / {{ m.unlimited ? '不限' : fmtNum(m.limit) }}
              <span class="quota-unit">{{ m.unit }}</span>
              <span v-if="m.exceeded" class="quota-bad">超限</span>
              <span v-else-if="m.limit >= 0 && percentOf(m) > 90" class="quota-warn">接近上限</span>
            </div>
            <div class="quota-edit">
              <el-input-number
                v-if="isAdminUser"
                v-model="quota.edit[m.metric]"
                :min="-1" :step="1" :disabled="!canEditQuota"
                size="small" controls-position="right" style="width: 124px"
              />
              <span v-else class="hint">{{ m.source === 'default' ? '缺省档' : '本租户' }}</span>
            </div>
          </div>
        </div>

        <div v-if="isAdminUser" class="row" style="gap: 10px; margin-top: 10px; align-items: center">
          <el-button
            size="small" type="primary" :loading="quota.saving" :disabled="!canEditQuota"
            @click="saveQuota"
          >
            保存配额
          </el-button>
          <span class="hint">-1 = 不限；单位见各行。修改会写一条 quota.updated 审计。</span>
        </div>
        <el-alert
          v-if="quota.saveError"
          type="error" :closable="false" show-icon style="margin-top: 10px"
          :title="withFix(quota.saveError, quota.saveFixes)"
        />
        <div class="hint" style="margin-top: 8px">
          租户：<span class="mono">{{ quota.tenant || '—' }}</span> ·
          今天 = UTC 自然日（北京时间 08:00 换日）·
          <span class="mono">api_calls_day</span> 只统计可归因到租户账号的审计（记成 anonymous 的请求不计入）。
        </div>
      </template>
    </div>

    <div class="grid g2" style="margin-top: 12px">
      <div class="card">
        <div class="card-h"><b>环境与容量</b><span class="sub">支持矩阵（K 轴）</span></div>
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="操作系统">{{ envInfo.os }}</el-descriptions-item>
          <el-descriptions-item label="浏览器">{{ envInfo.browser }}</el-descriptions-item>
          <el-descriptions-item label="运行时">{{ envInfo.runtime }}</el-descriptions-item>
          <el-descriptions-item label="数据库">{{ envInfo.db }}</el-descriptions-item>
          <el-descriptions-item label="模型">{{ envInfo.model }}</el-descriptions-item>
          <el-descriptions-item label="当前模式">{{ envInfo.mode }}</el-descriptions-item>
        </el-descriptions>
        <div class="hint" style="margin-top: 8px">
          越界环境不阻断，但报告必须标注「未验证环境」；断网可用（纯规则模式）。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>容量与成本</b><span class="sub">每次体检出一张成本卡</span></div>
        <el-table :data="cost" size="small">
          <el-table-column prop="k" label="指标" width="150" />
          <el-table-column prop="v" label="当前" width="120" />
          <el-table-column prop="t" label="目标" min-width="140" />
        </el-table>
        <div class="hint" style="margin-top: 8px">
          核心指标：<b>单个真实缺口的成本</b>。它下降说明系统变有用；上升说明规则在退化。
        </div>
      </div>
    </div>

    <div class="card">
      <div class="card-h">
        <b>界面状态自查（四态）</b>
        <span class="sub">我们要求别人的四态，自己先过一遍；四种失败各有各的说法</span>
      </div>
      <div class="grid g4" style="align-items: start">
        <div>
          <div class="hint" style="margin-bottom: 6px">① 空态</div>
          <EmptyState icon="Files" title="暂无数据" desc="还没有记录；可新建或导入" />
        </div>
        <div>
          <div class="hint" style="margin-bottom: 6px">② 加载态</div>
          <div style="padding: 20px 8px">
            <el-skeleton :rows="3" animated />
          </div>
        </div>
        <div>
          <div class="hint" style="margin-bottom: 6px">③ 错误态（未连接）</div>
          <ErrorState kind="offline" detail="GET /api/health → ECONNREFUSED" @retry="noop" @help="noop" />
        </div>
        <div>
          <div class="hint" style="margin-bottom: 6px">④ 无权限</div>
          <ErrorState kind="denied" detail="403 ACC-403-001（开发不可写裁决区）" @retry="noop" @help="noop" />
        </div>
      </div>
    </div>

    <div class="card">
      <div class="card-h"><b>单人模式下的四个环节</b></div>
      <el-table :data="singleRules" size="small">
        <el-table-column prop="k" label="环节" width="150" />
        <el-table-column prop="v" label="做法" min-width="360" />
        <el-table-column prop="risk" label="残余风险" min-width="220" show-overflow-tooltip />
      </el-table>
    </div>

    <div class="card">
      <div class="card-h">
        <b>甲方视角与只读</b>
        <span class="sub">角色级只读，不是“把按钮藏起来”</span>
        <span class="right">
          <el-tag size="small" :type="isClient ? 'warning' : 'info'" effect="plain">
            当前角色：{{ roleName }}{{ isClient ? ' · 只读' : ' · 可写' }}
          </el-tag>
        </span>
      </div>

      <el-alert
        type="info" :closable="false" show-icon style="margin-bottom: 10px"
        title="client（甲方）为只读角色：不能登记/修改缺口、不能派单、不能审批豁免、不能签字，也不能改通知通道。"
        description="前端已禁用全部写操作按钮；本演示无后端，服务端 403 尚未验证，接入后必须在服务端再校验一次。"
      />

      <el-table :data="clientScope" size="small">
        <el-table-column prop="scope" label="范围" width="190" />
        <el-table-column prop="visible" label="甲方可见性" width="150" />
        <el-table-column label="状态" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="statusTag(row.status)" effect="plain">{{ row.status }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明" min-width="380" />
      </el-table>

      <div class="hint" style="margin-top: 8px">
        已做：只读按钮禁用 + 顶部只读横幅 + 全局「显示技术编码」默认关闭。
        未做：导出脱敏（见缺口 F-0006）、项目级数据隔离的服务端校验。
      </div>
    </div>

    <div class="card">
      <div class="card-h">
        <b>浏览器与信创兼容</b>
        <span class="sub">已验的写已验，未验的写未验</span>
        <span class="right"><el-tag size="small" type="warning" effect="plain">未验证环境需现场复验</el-tag></span>
      </div>

      <el-table :data="compat" size="small">
        <el-table-column prop="env" label="环境" width="220" />
        <el-table-column prop="kind" label="类型" width="120" />
        <el-table-column label="验证状态" width="110">
          <template #default="{ row }">
            <el-tag size="small" :type="row.ok ? 'success' : 'warning'" :effect="row.ok ? 'plain' : 'dark'">
              {{ row.ok ? '已验' : '未验' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明 / 现场要验什么" min-width="420" />
      </el-table>

      <el-alert
        type="warning" :closable="false" show-icon style="margin-top: 10px"
        title="未验证环境的提示口径"
        description="不得写“兼容/支持”；报告与验收单必须标注「未验证环境」，并写明未执行的环境与用例，避免把“能打开”当成“已验收”。"
      />
      <div class="wording">
        建议原句：<span class="mono">“本次验收未在 ______ 浏览器 / ______ 操作系统上执行，相关结论不构成兼容性承诺。”</span>
      </div>
      <div class="hint" style="margin-top: 6px">
        <b>已做</b>：Chrome / Edge 实测（1600×1150 逐页截图核对）。
        <b>未做</b>：360、奇安信、红莲花、麒麟、统信实测与打印 / 字体专项，需在目标机器上用同一用例重跑并留存截图与版本号。
      </div>
    </div>

    <div class="card">
      <div class="card-h">
        <b>无障碍声明</b>
        <span class="sub">按当前代码逐条写，不宣称“已无障碍适配”</span>
        <span class="right"><el-tag size="small" type="info" effect="plain">状态：已做 / 部分 / 未做</el-tag></span>
      </div>

      <el-table :data="a11y" size="small">
        <el-table-column prop="item" label="项目" width="160" />
        <el-table-column label="状态" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="statusTag(row.status)" effect="plain">{{ row.status }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="detail" label="已做 / 未做的具体内容" min-width="560" />
      </el-table>

      <div class="hint" style="margin-top: 8px">
        结论：键盘可达、焦点可见、减少动效已实现；对比度部分达标；屏幕阅读器全量走查与色盲/高对比模式尚未做。
        未做项按 P1 排期，验收材料中不得写“已通过 WCAG 2.1 AA”。
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { request } from '@/api/client'
import { envInfo } from '@/data/mock'
import { canWrite } from '@/stores/app'
import { isClient } from '@/stores/app'
import { prefs, setThreshold, savePrefs } from '@/stores/prefs'
import { session } from '@/auth/session'
import EmptyState from '@/components/EmptyState.vue'
import ErrorState from '@/components/ErrorState.vue'

const single = ref(true)
const hours = ref(24)
const llm = ref(true)
const egress = ref(false)
const noop = () => {}

const roleName = computed(() => session.user?.roleName || '未登录')

// ------------------------------------------------------------------ 配额与用量
// 只读仍是“真数据”：离线时不展示任何伪造配额；失败必须显示 error + fixes[0]。
const METRIC_META = {
  project: { label: '项目', unit: '个' },
  order: { label: '工单', unit: '条' },
  evidence_mb: { label: '证据容量', unit: 'MB' },
  run: { label: '测试执行', unit: '次' },
  signature: { label: '签字', unit: '次' },
  api_calls_day: { label: '每日 API 调用', unit: '次/日' },
}
const METRIC_ORDER = ['project', 'order', 'evidence_mb', 'run', 'signature', 'api_calls_day']

const quota = reactive({
  loading: true,
  offline: false,
  error: '',
  fixes: [],
  tenant: '',
  metrics: [],
  edit: {},
  saving: false,
  saveError: '',
  saveFixes: [],
})

const isAdminUser = computed(() => session.user?.role === 'admin')
const canEditQuota = computed(
  () => isAdminUser.value && !quota.offline && !quota.loading && !quota.saving,
)

function withFix(error, fixes) {
  const first = Array.isArray(fixes) && fixes.length ? String(fixes[0]) : ''
  return first ? `${error}（${first}）` : String(error || '')
}

function fmtNum(value) {
  const n = Number(value)
  if (!Number.isFinite(n)) return '0'
  return n.toLocaleString('zh-CN', { maximumFractionDigits: 2 })
}

function percentOf(m) {
  const limit = Number(m.limit)
  const used = Number(m.used)
  if (!Number.isFinite(limit) || limit < 0) return 0
  if (limit === 0) return used > 0 ? 100 : 0
  return Math.min(100, Math.round((used / limit) * 1000) / 10)
}

function quotaColor(m) {
  if (m.exceeded) return '#F56C6C'
  if (m.limit < 0) return '#909399'
  if (percentOf(m) > 90) return '#E6A23C'
  return '#2563EB'
}

function normalizeMetric(name, raw) {
  const src = raw && typeof raw === 'object' ? raw : {}
  const meta = METRIC_META[name] || { label: name, unit: '' }
  const limit = Number(src.limit)
  const used = Number(src.used)
  return {
    metric: name,
    label: meta.label,
    unit: String(src.unit || meta.unit),
    used: Number.isFinite(used) ? used : 0,
    limit: Number.isFinite(limit) ? limit : -1,
    unlimited: src.unlimited === true || !Number.isFinite(limit) || limit < 0,
    exceeded: src.exceeded === true,
    source: String(src.source || 'default'),
  }
}

async function loadQuota() {
  quota.loading = true
  quota.error = ''
  quota.fixes = []
  const r = await request('GET', '/quota')
  quota.loading = false
  if (!r.ok) {
    // 网络失败 = 离线；其它失败（401/403/500）保留错误与 fixes[0]
    quota.offline = r.kind === 'network'
    quota.error = r.error || '读取配额失败'
    quota.fixes = Array.isArray(r.fixes) ? r.fixes : []
    quota.metrics = []
    quota.edit = {}
    return
  }
  quota.offline = false
  const d = r.data && typeof r.data === 'object' ? r.data : {}
  const list = Array.isArray(d.metrics) ? d.metrics : []
  quota.tenant = String(d.tenant_id || '')
  quota.metrics = METRIC_ORDER.map((name) => normalizeMetric(name, list.find((m) => m && m.metric === name)))
  const edit = {}
  for (const m of quota.metrics) edit[m.metric] = m.limit
  quota.edit = edit
}

async function saveQuota() {
  if (!canEditQuota.value) return
  quota.saveError = ''
  quota.saveFixes = []
  const limits = {}
  let changed = false
  for (const m of quota.metrics) {
    const value = Number(quota.edit[m.metric])
    if (!Number.isInteger(value) || value < -1) {
      quota.saveError = `${m.label} 限额必须是 >= -1 的整数（-1 = 不限）`
      return
    }
    if (value !== Number(m.limit)) {
      limits[m.metric] = value
      changed = true
    }
  }
  if (!changed) {
    ElMessage.info('没有改动')
    return
  }
  quota.saving = true
  const r = await request('PUT', '/quota', { limits })
  quota.saving = false
  if (!r.ok) {
    quota.offline = r.kind === 'network'
    quota.saveError = r.error || '保存配额失败'
    quota.saveFixes = Array.isArray(r.fixes) ? r.fixes : []
    return
  }
  ElMessage.success('配额已保存')
  await loadQuota()
}

onMounted(loadQuota)

// 门槛默认值：与 stores/prefs.js 的 DEFAULT 一致（该文件不允许改，这里只用于「恢复默认」）
const THRESHOLD_DEFAULTS = { evidenceRate: 95, p0Cap: 15, waiverWarnDays: 30, idleMinutes: 30 }

function saveThreshold(key) {
  if (isClient.value) return
  setThreshold(key, Number(prefs[key]))
  ElMessage.success('已保存')
}

function restoreDefaults() {
  if (isClient.value) return
  for (const [key, value] of Object.entries(THRESHOLD_DEFAULTS)) setThreshold(key, value)
  savePrefs()
  ElMessage.success('已保存')
}

function statusTag(status) {
  return { 已做: 'success', 部分: 'warning', 未做: 'danger' }[status] || 'info'
}

const perms = [
  { obj: 'Plan 计划', dev: 'R', wb: 'R', bb: 'R', qs: 'W', probe: '—' },
  { obj: 'Capability', dev: 'R', wb: 'R', bb: 'R', qs: 'W', probe: '—' },
  { obj: 'Task', dev: 'R', wb: 'R', bb: 'W', qs: 'R', probe: 'R' },
  { obj: 'Evidence', dev: 'R', wb: 'W', bb: 'W', qs: 'R', probe: 'W' },
  { obj: 'Finding', dev: 'RW*', wb: 'W', bb: 'W', qs: 'W', probe: 'W' },
  { obj: 'Gate', dev: 'R', wb: 'R', bb: 'R', qs: 'W', probe: 'R' },
  { obj: 'Waiver', dev: 'R', wb: 'R', bb: 'R', qs: 'W', probe: '—' },
  { obj: 'Signature', dev: '—', wb: '—', bb: '—', qs: 'W', probe: '—' },
  { obj: 'Deliverable', dev: 'W', wb: 'R', bb: 'R', qs: 'W', probe: 'R' },
]

const cost = [
  { k: '本次体检 token', v: '184k', t: '预算 500k' },
  { k: '折算费用', v: '¥0.00（本地）', t: '—' },
  { k: '证据增量', v: '1.2 GB', t: '≤ 2 TB 总量' },
  { k: '人工复核', v: '38 分钟', t: '≤ 60 分钟' },
  { k: '发现真实缺口', v: '3 条', t: '—' },
  { k: '单个缺口成本', v: '13 分钟', t: '趋势下降' },
]

const singleRules = [
  { k: '豁免审批', v: '延迟复核 24h 自动生效，必须先写理由', risk: '无人当场质疑' },
  { k: '裁剪不适用', v: '同上，并在报告标注未确认', risk: '长期累积不适用项' },
  { k: '签字', v: '单人签字有效，快照标 mode=单人模式', risk: '责任集中在一人' },
  { k: '外部复核人', v: '可选：只读 + 驳回权，不占席位', risk: '依赖外部意愿' },
]

const clientScope = [
  { scope: '结论与门禁结果', visible: '可见（只读）', status: '已做', note: '报告首页给结论与依据；不提供通过/不通过的操作按钮' },
  { scope: '缺口摘要', visible: '可见（只读）', status: '已做', note: '现象 / 期望 / 实际 / 证据；开发内部责任推演不展示' },
  { scope: '证据清单与哈希', visible: '可见 / 可下载', status: '已做', note: '缺证据的结论标注“无证据 = 无效”，不隐藏' },
  { scope: '签字快照与版本', visible: '可见（只读）', status: '已做', note: '版本、标准绑定、证据哈希均只读，事后修改会对不上快照' },
  { scope: '内部技术编码', visible: '默认隐藏', status: '已做', note: '「显示技术编码」开关统一控制；术语与编码对照页可查' },
  { scope: '裁决操作（签字 / 豁免 / 争议）', visible: '不可见 / 不可操作', status: '已做', note: '仅验收方（qs）可写；client 前端禁用，服务端 403 待接入验证' },
  { scope: 'AI 提示词与原始输出', visible: '不可见', status: '已做', note: '只保留模型、prompt 哈希、输入证据编号与是否采用' },
  { scope: '其他项目数据', visible: '不可见', status: '部分', note: '前端按项目上下文切换；真正的租户隔离需服务端按项目鉴权' },
  { scope: '导出脱敏', visible: '—', status: '未做', note: '当前导出含全字段（F-0006）；甲方导出前需人工确认，不能直接外发' },
]

const compat = [
  { env: 'Chrome 131+', kind: '国外主流', ok: true, note: '开发与演示环境；1600×1150 逐页截图核对，打印 / 下载可用' },
  { env: 'Edge 131+', kind: '国外主流', ok: true, note: 'Chromium 内核，与 Chrome 同源验证；Windows 自带环境可用' },
  { env: '360 安全浏览器（极速模式）', kind: '国产', ok: false, note: '需现场验证：内核版本、打印分页、文件下载、企业策略拦截' },
  { env: '奇安信可信浏览器', kind: '国产信创', ok: false, note: '需现场验证：证书/国密策略、剪贴板、下载目录、缩放' },
  { env: '红莲花浏览器', kind: '国产信创', ok: false, note: '需现场验证：JS 引擎与 CSS 兼容、表格滚动、打印' },
  { env: '麒麟 OS（Kylin V10）', kind: '国产 OS', ok: false, note: '需现场验证：安装包、中文字体、打印驱动、桌面分辨率' },
  { env: '统信 UOS', kind: '国产 OS', ok: false, note: '需现场验证：安装包、中文字体、打印与文件关联' },
]

const a11y = [
  { item: '键盘可达', status: '已做', detail: '页面顶部「跳到主内容」；导航、筛选、表单、对话框可用 Tab 走完；Esc 关闭弹层' },
  { item: '焦点可见', status: '已做', detail: ':focus-visible 统一 2px #2563EB 外框，键盘用户能看清当前位置' },
  { item: '减少动效', status: '已做', detail: 'prefers-reduced-motion: reduce 时全局动画、过渡降到 0.01ms' },
  { item: '对比度', status: '部分', detail: '正文 #1F2937 / 白 ≈ 14:1 达标；辅助文字 #9CA3AF / 白 ≈ 2.5:1，未达 4.5:1' },
  { item: '屏幕阅读器全量', status: '未做', detail: '未做读屏逐页走查；表格、时间线、图表缺少完整 aria 语义与播报顺序验证' },
  { item: '色盲模式', status: '未做', detail: '无高对比 / 色盲主题；状态标签已同时用文字 + 颜色，但仍依赖颜色区分严重度' },
  { item: '200% 缩放', status: '部分', detail: '1600 宽度下布局正常；1366 窄屏部分表格需横向滚动，未做 200% 缩放专项走查' },
]
</script>

<style scoped>
.wording {
  margin-top: 8px;
  background: #fffdf8;
  border: 1px dashed #f0d9b5;
  border-radius: 8px;
  padding: 8px 10px;
  font-size: 12px;
  color: #92400e;
  line-height: 1.8;
}

/* 门槛卡：数值与控件同一行，说明在下方单独成行（不挤压表单标签） */
.thr-line {
  display: flex;
  align-items: center;
  gap: 12px;
  width: 100%;
}
.thr-val {
  flex: 0 0 auto;
  min-width: 46px;
  text-align: right;
  font-weight: 600;
  color: #1f2937;
}
.thr-unit {
  flex: 0 0 auto;
  color: var(--ah-text-2);
  font-size: 12px;
}

/* 配额区块：一行一个 metric；窄屏退化为两行，避免进度条被挤压 */
.quota-rows {
  display: flex;
  flex-direction: column;
  gap: 10px;
}
.quota-row {
  display: grid;
  grid-template-columns: 150px 1fr 240px 140px;
  align-items: center;
  gap: 12px;
}
.quota-name {
  display: flex;
  align-items: baseline;
  gap: 8px;
}
.quota-metric {
  font-size: 11px;
  color: var(--ah-text-2);
}
.quota-nums {
  font-size: 12px;
  color: #1f2937;
  white-space: nowrap;
}
.quota-unit {
  color: var(--ah-text-2);
}
.quota-bad {
  margin-left: 6px;
  font-weight: 600;
  color: #f56c6c;
}
.quota-warn {
  margin-left: 6px;
  font-weight: 600;
  color: #e6a23c;
}
.quota-edit {
  text-align: right;
}
@media (max-width: 1100px) {
  .quota-row {
    grid-template-columns: 120px 1fr;
  }
  .quota-nums,
  .quota-edit {
    grid-column: 2;
    text-align: left;
  }
}
</style>
