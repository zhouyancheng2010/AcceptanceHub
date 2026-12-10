<template>
  <div>
    <!-- 离线：审计页不展示任何伪造数据，只说明“读不到” -->
    <el-alert
      v-if="offline"
      class="offline-bar"
      type="warning"
      :closable="false"
      show-icon
      title="后端不可用：审计链当前只读、无法加载"
      description="本页不会用示例数据冒充真实审计记录。恢复后端服务后点「刷新」或重新加载页面。"
    />

    <div class="card">
      <div class="card-h">
        <b>审计日志</b>
        <span class="sub">append-only 哈希链 · 谁 / 何时 / 对什么 / 改了什么</span>
        <span class="right">
          <el-tag size="small" type="info" effect="plain">服务端审计链 · 只读</el-tag>
          <el-button size="small" :loading="loading" @click="reload(true)">刷新</el-button>
        </span>
      </div>

      <div class="row statusline">
        <el-tag size="small" effect="plain" type="info">
          当前角色：{{ roleLabel }}
        </el-tag>
        <el-tag size="small" effect="plain" :type="offline ? 'danger' : 'success'">
          后端状态：{{ offline ? '离线' : '在线' }}
        </el-tag>
        <span class="hint">
          数据源：GET /api/v1/audit（base64(seq) 倒序游标） + GET /api/v1/audit/verify（全链复算）
        </span>
        <span class="spacer"></span>
        <span class="hint">admin/qs 可查全部；dev/wb/bb 仅本人或参与项目；client 403</span>
      </div>

      <!-- 顶部状态卡：事件总数 / 链状态 / 尾哈希 / 最后写入时间 -->
      <div class="grid g4 stats">
        <div class="kpi">
          <div class="k">事件总数</div>
          <div class="v">{{ eventCount }}</div>
          <div class="f">{{ verifyResult ? '来自 /audit/verify 全链复算' : '来自 /audit 列表 total' }}</div>
        </div>
        <div class="kpi" :class="chainState.cls">
          <div class="k">链状态</div>
          <div class="v chain-v">{{ chainState.text }}</div>
          <div class="f">{{ chainState.foot }}</div>
        </div>
        <div class="kpi">
          <div class="k">尾哈希前 16 位</div>
          <div class="v mono hash-v">{{ tailShort }}</div>
          <div class="f">sha256(canonical) · 最新一条</div>
        </div>
        <div class="kpi">
          <div class="k">最后写入时间</div>
          <div class="v time-v">{{ lastWriteAt }}</div>
          <div class="f">列表最新一条（seq 最大）</div>
        </div>
      </div>

      <!-- 校验结果横幅：失败必须红色并给出断裂 seq -->
      <el-alert
        v-if="verifyError"
        class="err-bar"
        type="error"
        :closable="false"
        show-icon
        :title="'链路复核失败：' + verifyError"
        :description="verifyFixes.length ? '建议：' + verifyFixes[0] : '请检查后端日志或运行 python scripts/verify-audit.py 交叉验证'"
      />
      <el-alert
        v-else-if="verifyResult && !verifyResult.chain_ok"
        class="err-bar"
        type="error"
        :closable="false"
        show-icon
        :title="brokenTitle"
      >
        <template #default>
          <div>{{ brokenDesc }}</div>
          <div v-if="verifyResult.problems.length" class="problem-list">
            <div v-for="(p, i) in verifyResult.problems" :key="i" class="problem-item">· {{ p }}</div>
            <div v-if="verifyResult.problems_total > verifyResult.problems.length" class="hint">
              仅显示前 {{ verifyResult.problems.length }} 条，共 {{ verifyResult.problems_total }} 条问题。
            </div>
          </div>
        </template>
      </el-alert>
      <el-alert
        v-else-if="verifyResult"
        class="ok-bar"
        type="success"
        :closable="false"
        show-icon
        :title="'审计链校验通过：' + verifyResult.events + ' 条事件，尾哈希 ' + tailShort + '…'"
        description="逐条按 scripts/verify-audit.py 的 canonical 复算 hash，并校验 prev_hash 链与 seq 连续性。"
      />

      <el-alert
        v-if="loadError && !offline"
        class="err-bar"
        type="error"
        :closable="false"
        show-icon
        :title="'加载失败：' + loadError"
        :description="loadFixes.length ? '建议：' + loadFixes[0] : ''"
      />

      <!-- 筛选：服务端过滤（target / actor / action） -->
      <div class="row filters">
        <el-input
          v-model="filters.target"
          size="small"
          placeholder="target（精确）"
          clearable
          style="width: 190px"
          @keyup.enter="reload(true)"
        />
        <el-input
          v-model="filters.actor"
          size="small"
          placeholder="actor（user_id）"
          clearable
          style="width: 180px"
          @keyup.enter="reload(true)"
        />
        <el-input
          v-model="filters.action"
          size="small"
          placeholder="action（如 api.request）"
          clearable
          style="width: 200px"
          @keyup.enter="reload(true)"
        />
        <el-button size="small" type="primary" :loading="loading" @click="reload(true)">查询</el-button>
        <el-button v-if="hasFilter" size="small" text @click="resetFilters">清空筛选</el-button>
        <span class="spacer"></span>
        <el-button size="small" :loading="verifying" @click="runVerify(true)">重新校验链</el-button>
      </div>

      <el-table
        v-loading="loading"
        :data="rows"
        size="small"
        row-key="seq"
        class="audit-table"
        @row-click="openRow"
      >
        <el-table-column label="时间" width="168">
          <template #default="{ row }">
            <span class="mono">{{ fmtAt(row.at) }}</span>
          </template>
        </el-table-column>
        <el-table-column label="actor" width="150">
          <template #default="{ row }">
            <span class="mono">{{ row.actor || '—' }}</span>
          </template>
        </el-table-column>
        <el-table-column label="role" width="82">
          <template #default="{ row }">
            <el-tag size="small" effect="plain" type="info">{{ row.role || '—' }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="action" min-width="170">
          <template #default="{ row }">
            <span class="mono">{{ row.action }}</span>
          </template>
        </el-table-column>
        <el-table-column label="target" min-width="170" show-overflow-tooltip>
          <template #default="{ row }">
            <span class="mono">{{ row.target || '—' }}</span>
          </template>
        </el-table-column>
        <el-table-column label="hash" width="132">
          <template #default="{ row }">
            <span class="mono" :title="row.hash">{{ hashShort(row.hash) }}</span>
          </template>
        </el-table-column>
        <template #empty>
          <EmptyState
            :title="offline ? '后端不可用，无法加载审计' : hasFilter ? '没有符合条件的审计事件' : '暂无审计事件'"
            :desc="offline ? '恢复后端后刷新；离线不展示任何伪造审计数据' : hasFilter ? '清空筛选条件，或确认当前角色的查询范围' : '系统还没有写入任何审计事件'"
          />
        </template>
      </el-table>

      <div class="row pager">
        <span class="hint">
          已加载 {{ rows.length }} 条 / 匹配 {{ total }} 条 · 倒序（seq DESC）· 分页只用 cursor=base64(seq)，不用 offset
        </span>
        <span class="spacer"></span>
        <el-button
          v-if="nextCursor"
          size="small"
          type="primary"
          plain
          :loading="loading"
          :disabled="offline"
          @click="loadMore"
        >加载更多</el-button>
        <span v-else class="hint">已到末页</span>
      </div>
    </div>

    <!-- 复核详情：问题列表与两个实现的交叉验证入口 -->
    <div class="card">
      <div class="card-h">
        <b>链路复核明细</b>
        <span class="sub">与离线校验脚本同源：scripts/verify-audit.py</span>
        <span class="right">
          <el-tag size="small" :type="verifyResult && verifyResult.chain_ok ? 'success' : verifyResult ? 'danger' : 'info'" effect="plain">
            {{ chainState.text }}
          </el-tag>
        </span>
      </div>
      <div class="grid g3">
        <div class="trace-box">
          <div class="k">复算事件数</div>
          <div class="v">{{ verifyResult ? verifyResult.events : '—' }}</div>
          <div class="hint">{{ verifyResult ? '按 seq 升序逐条复算' : '尚未校验' }}</div>
        </div>
        <div class="trace-box">
          <div class="k">第一处断裂</div>
          <div class="v">{{ verifyResult && verifyResult.broken_at !== null ? 'seq=' + verifyResult.broken_at : '无' }}</div>
          <div class="hint">{{ verifyResult && verifyResult.chain_ok ? 'prev_hash / hash / seq 全部连续' : '断裂 seq 由服务端返回' }}</div>
        </div>
        <div class="trace-box">
          <div class="k">交叉验证命令</div>
          <div class="v mono" style="font-size: 12px">python scripts/verify-audit.py --db &lt;db&gt;</div>
          <div class="hint">离线脚本与端点必须得到同一个结论</div>
        </div>
      </div>
      <div v-if="verifyResult && !verifyResult.chain_ok && verifyResult.problems.length" class="problem-list" style="margin-top: 10px">
        <div class="problem-item" v-for="(p, i) in verifyResult.problems" :key="'d' + i">· {{ p }}</div>
      </div>
      <div class="hint" style="margin-top: 10px">
        复算位置：<code>server/api_audit.cpp</code> 的 <code>canonical_json</code> + <code>handle_verify</code>；
        键序固定为 <code>action, actor, at, detail, prev_hash, role, seq, server_at, target</code>，
        中文原样 UTF-8，键排序、无空格、先取号再算哈希。
      </div>
    </div>

    <!-- 单条详情：detail 是 JSON 时美化显示 -->
    <el-drawer v-model="drawer" :title="drawerTitle" size="720px">
      <template v-if="current">
        <el-descriptions :column="2" border size="small">
          <el-descriptions-item label="seq">{{ current.seq }}</el-descriptions-item>
          <el-descriptions-item label="时间">{{ current.at }}</el-descriptions-item>
          <el-descriptions-item label="actor">{{ current.actor }}</el-descriptions-item>
          <el-descriptions-item label="role">{{ current.role }}</el-descriptions-item>
          <el-descriptions-item label="action">{{ current.action }}</el-descriptions-item>
          <el-descriptions-item label="target">{{ current.target || '—' }}</el-descriptions-item>
        </el-descriptions>

        <div class="detail-block">
          <div class="detail-k">hash</div>
          <div class="mono break">{{ current.hash }}</div>
        </div>
        <div class="detail-block">
          <div class="detail-k">prev_hash</div>
          <div class="mono break">{{ current.prev_hash }}</div>
        </div>
        <div class="detail-block">
          <div class="detail-k">detail（JSON 美化）</div>
          <pre class="detail-json">{{ prettyDetail }}</pre>
        </div>

        <div class="hint" style="margin-top: 10px">
          审计记录 append-only：不可修改、不可删除；更正只能追加新事件，不覆盖历史。
        </div>
      </template>
      <EmptyState v-else title="未选择事件" desc="点列表任意一行查看该条审计的完整 detail" />
    </el-drawer>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref } from 'vue'
import { ElMessage } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import { session } from '@/auth/session'
import { getAudit, listAudit, verifyAudit } from '@/api/audit'

const PAGE_LIMIT = 50

const rows = ref([])
const nextCursor = ref('')
const total = ref(0)
const loading = ref(false)
const verifying = ref(false)
const offline = ref(false)
const loadError = ref('')
const loadFixes = ref([])
const verifyError = ref('')
const verifyFixes = ref([])
const verifyResult = ref(null)

const filters = reactive({ target: '', actor: '', action: '' })

const ROLE_LABEL = {
  admin: '管理员',
  qs: '验收方',
  dev: '开发',
  wb: '白盒',
  bb: '黑盒',
  client: '甲方（只读）',
}

const roleLabel = computed(() => ROLE_LABEL[session.user?.role] || session.user?.role || '未登录')
const hasFilter = computed(() => !!(filters.target.trim() || filters.actor.trim() || filters.action.trim()))

function fmtAt(v) {
  const s = String(v || '')
  if (!s) return '—'
  const d = new Date(s)
  if (Number.isNaN(d.getTime())) return s
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`
}

const lastWriteAt = computed(() => (rows.value.length ? fmtAt(rows.value[0].at) : '—'))
const tailShort = computed(() => {
  const h = verifyResult.value?.tail_hash || ''
  return h ? h.slice(0, 16) : '—'
})
const eventCount = computed(() => (verifyResult.value ? verifyResult.value.events : total.value))

const chainState = computed(() => {
  const v = verifyResult.value
  if (!v) {
    return { text: '未校验', cls: '', foot: '点「重新校验链」执行 /audit/verify' }
  }
  if (v.chain_ok) {
    return { text: '正常', cls: 'ok', foot: 'prev_hash / hash / seq 全部连续' }
  }
  if (v.events === 0) {
    return { text: '空链', cls: 'bad', foot: '没有任何审计事件' }
  }
  if (v.broken_at !== null) {
    return { text: '断在第 ' + v.broken_at + ' 条', cls: 'bad', foot: '第一处断裂 seq=' + v.broken_at }
  }
  return { text: '异常', cls: 'bad', foot: '复核未通过，见问题列表' }
})

const brokenTitle = computed(() => {
  const v = verifyResult.value
  if (!v) return ''
  if (v.events === 0) return '审计链校验失败：没有任何审计事件'
  if (v.broken_at !== null) return '审计链断裂：第一处 seq=' + v.broken_at
  return '审计链校验失败'
})

const brokenDesc = computed(() => {
  const v = verifyResult.value
  if (!v) return ''
  const head = '共复算 ' + v.events + ' 条事件；下方是服务端返回的问题列表。'
  return v.problems_total > v.problems.length
    ? head + '（共 ' + v.problems_total + ' 条，仅显示前 ' + v.problems.length + ' 条）'
    : head
})

function hashShort(h) {
  return h ? String(h).slice(0, 12) : '—'
}

const drawer = ref(false)
const current = ref(null)
const drawerTitle = computed(() => (current.value ? `审计 #${current.value.seq} · ${current.value.action}` : '审计详情'))
const prettyDetail = computed(() => {
  const raw = String(current.value?.detail || '')
  if (!raw) return '（空）'
  try {
    const parsed = JSON.parse(raw)
    return JSON.stringify(parsed, null, 2)
  } catch {
    return raw
  }
})

function errText(r) {
  const fixes = Array.isArray(r?.fixes) ? r.fixes.filter(Boolean) : []
  return [r?.error || '请求失败', fixes[0]].filter(Boolean).join(' · ')
}

/**
 * 拉列表。reset=true 时重置游标与已加载数据；否则用 next_cursor 追加。
 */
async function reload(reset = true) {
  if (offline.value && !reset) return
  if (reset) {
    nextCursor.value = ''
    rows.value = []
  }
  loading.value = true
  loadError.value = ''
  loadFixes.value = []

  const r = await listAudit({
    target: filters.target,
    actor: filters.actor,
    action: filters.action,
    cursor: reset ? '' : nextCursor.value,
    limit: PAGE_LIMIT,
  })

  loading.value = false
  if (!r.ok) {
    if (r.kind === 'network') offline.value = true
    loadError.value = r.error || '请求失败'
    loadFixes.value = r.fixes || []
    return
  }

  offline.value = false
  rows.value = reset ? r.items : rows.value.concat(r.items)
  nextCursor.value = r.next_cursor
  total.value = r.total
}

async function loadMore() {
  if (!nextCursor.value) return
  await reload(false)
}

function resetFilters() {
  filters.target = ''
  filters.actor = ''
  filters.action = ''
  reload(true)
}

/**
 * 全链复核。showToast=true 用于「重新校验链」按钮的手动反馈；
 * 首次进页面也调用，但只在横幅/状态卡里体现。
 */
async function runVerify(showToast = false) {
  verifying.value = true
  verifyError.value = ''
  verifyFixes.value = []
  const r = await verifyAudit()
  verifying.value = false

  if (!r.ok) {
    if (r.kind === 'network') offline.value = true
    verifyError.value = r.error || '请求失败'
    verifyFixes.value = r.fixes || []
    if (showToast) ElMessage.error('链路复核失败：' + errText(r))
    return
  }

  offline.value = false
  verifyResult.value = r
  if (!showToast) return
  if (r.chain_ok) {
    ElMessage.success(`审计链正常：${r.events} 条事件，尾哈希 ${String(r.tail_hash).slice(0, 16)}…`)
  } else if (r.broken_at !== null) {
    ElMessage.error(`审计链断裂：第一处 seq=${r.broken_at}`)
  } else {
    ElMessage.error('审计链校验失败：' + (r.problems[0] || '见问题列表'))
  }
}

async function openRow(row) {
  current.value = row
  drawer.value = true
  // 单条接口用于确认权限边界与最新内容；失败时仍展示列表行（不阻断查看）
  const r = await getAudit(row.seq)
  if (r.ok && r.item && r.item.seq) current.value = r.item
}

onMounted(async () => {
  await Promise.all([reload(true), runVerify(false)])
})
</script>

<style scoped>
.statusline {
  flex-wrap: wrap;
  margin-bottom: 12px;
}
.stats {
  margin-bottom: 12px;
}
.kpi .v.chain-v {
  font-size: 20px;
  line-height: 1.25;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
.kpi .v.hash-v {
  font-size: 15px;
  letter-spacing: 0.2px;
  word-break: break-all;
}
.kpi .v.time-v {
  font-size: 15px;
  font-weight: 600;
}
.filters {
  flex-wrap: wrap;
  margin: 12px 0;
}
.err-bar,
.ok-bar {
  margin-bottom: 10px;
}
.problem-list {
  margin-top: 6px;
  font-size: 12px;
  line-height: 1.8;
  max-height: 220px;
  overflow: auto;
}
.problem-item {
  font-family: Consolas, 'Courier New', monospace;
  color: #b91c1c;
  word-break: break-all;
}
.pager {
  margin-top: 12px;
  flex-wrap: wrap;
}
.trace-box {
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 8px 10px;
  background: #fafbfe;
  min-width: 0;
}
.trace-box .k {
  color: var(--ah-text-3);
  font-size: 12px;
}
.trace-box .v {
  font-weight: 600;
  margin: 2px 0;
}
.detail-block {
  margin-top: 12px;
}
.detail-k {
  color: var(--ah-text-3);
  font-size: 12px;
  margin-bottom: 4px;
}
.detail-json {
  background: #f7f9fc;
  border: 1px solid var(--ah-border);
  border-radius: 8px;
  padding: 10px 12px;
  font-family: Consolas, 'Courier New', monospace;
  font-size: 12px;
  line-height: 1.65;
  white-space: pre-wrap;
  word-break: break-all;
  max-height: 420px;
  overflow: auto;
  margin: 0;
}
.break {
  word-break: break-all;
}
</style>
