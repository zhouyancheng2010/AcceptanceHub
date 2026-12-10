<template>
  <div>
    <!-- 离线：顶部最高优先级提示，写按钮全部 disabled -->
    <el-alert
      v-if="state.offline"
      class="offline-bar"
      type="warning"
      :closable="false"
      show-icon
      title="后端不可用：当前为只读演示（数据来自内置示例）"
      description="所有写操作已禁用；恢复后端服务后点「刷新」或重新加载页面即可回到在线模式。"
    />

    <div class="card">
      <div class="card-h">
        <b>工单工作台</b>
        <span class="sub">外部开发 / 黑盒 / 白盒 AI 在这里承接工单、提交证据，等验收方复验</span>
        <span class="right">
          <el-tag size="small" type="info" effect="plain">{{ project }}</el-tag>
          <el-tag size="small" effect="plain" :type="role === 'client' ? 'info' : 'primary'">
            当前角色：{{ roleLabel }}
          </el-tag>
        </span>
      </div>

      <!-- 当前角色 / 项目 / 后端状态：这一行必须是可一眼看清的事实 -->
      <div class="row statusline">
        <el-tag size="small" effect="plain" :type="role === 'client' ? 'info' : 'primary'">
          当前角色：{{ roleLabel }}
        </el-tag>
        <el-select
      v-if="projectOptions.length > 1"
      :model-value="project"
      size="small"
      style="width: 200px"
      @change="switchProject"
    >
      <el-option v-for="p in projectOptions" :key="p.id" :label="p.name + '（' + p.id + '）'" :value="p.id" />
    </el-select>
    <el-tag v-else size="small" effect="plain" type="info">项目：{{ project || '无' }}</el-tag>
        <el-tag size="small" effect="plain" :type="state.offline ? 'danger' : 'success'">
          后端状态：{{ state.offline ? '离线' : '在线' }}
        </el-tag>
        <span class="hint">{{ state.offline ? '数据源：内置示例 JSON（只读）' : '数据源：GET /api/v1/orders（游标分页）' }}</span>
        <span class="spacer"></span>
        <el-button size="small" :loading="state.loading" @click="reload">刷新</el-button>
      </div>

      <!-- 政策句：这一页唯一不能被误解的一句话 -->
      <div class="policy" role="note">
        <el-icon :size="16"><InfoFilled /></el-icon>
        <span class="policy-text">提交 ≠ 通过：submitted 只代表改了，verified 才代表能算</span>
        <span class="policy-side">只有 qs / admin 能复验；dev / bb / wb 只能认领与提交</span>
      </div>

      <el-alert
        v-if="state.error"
        class="err-bar"
        type="error"
        :closable="false"
        show-icon
        :title="'加载失败：' + state.error"
        :description="loadFixes.length ? '建议：' + loadFixes[0] : ''"
      />

      <!-- 顶部统计（基于已加载数据） -->
      <div class="grid g5 stats">
        <div class="kpi">
          <div class="k">工单总数</div>
          <div class="v">{{ stats.total }}</div>
          <div class="f">{{ state.offline ? '内置示例数据' : '来自后端 API · 已加载' }}</div>
        </div>
        <div class="kpi bad">
          <div class="k">P0</div>
          <div class="v">{{ stats.p0 }}</div>
          <div class="f">未闭环 {{ stats.p0Open }} 条</div>
        </div>
        <div class="kpi warn">
          <div class="k">待承接</div>
          <div class="v">{{ stats.open }}</div>
          <div class="f">open：还没有人认领</div>
        </div>
        <div class="kpi">
          <div class="k">待复验</div>
          <div class="v">{{ stats.submitted }}</div>
          <div class="f">submitted：已改，未验证</div>
        </div>
        <div class="kpi ok">
          <div class="k">已闭环</div>
          <div class="v">{{ stats.verified }}</div>
          <div class="f">verified：复验通过{{ stats.rejected ? ` · 已退回 ${stats.rejected}` : '' }}</div>
        </div>
      </div>

      <!-- 筛选：状态/承接角色走服务端查询，严重度在已加载结果上过滤 -->
      <div class="row filters">
        <el-select v-model="fStatus" placeholder="全部状态" size="small" clearable style="width: 132px" @change="reload">
          <el-option v-for="s in STATUSES" :key="s" :label="STATUS_LABEL[s]" :value="s" />
        </el-select>
        <el-select v-model="fSeverity" placeholder="全部严重度" size="small" clearable style="width: 132px" @change="reload">
          <el-option v-for="s in severityOptions" :key="s" :label="s" :value="s" />
        </el-select>
        <el-select v-model="fAssignee" placeholder="全部承接角色" size="small" clearable style="width: 150px" @change="reload">
          <el-option v-for="r in roleOptions" :key="r" :label="roleLabelOf(r)" :value="r" />
        </el-select>
        <el-button v-if="hasFilter" size="small" text type="primary" @click="resetFilters">清空筛选</el-button>
        <span class="spacer"></span>
        <span class="hint" v-if="state.error">加载失败：{{ state.error }}</span>
      <span class="hint" v-else>共 {{ filtered.length }} / 已加载 {{ state.items.length }} 条 · 点任意一行查看复现命令与提交记录</span>
      </div>

      <el-table
        v-loading="state.loading"
        :data="filtered"
        size="small"
        row-key="id"
        class="orders-table"
        :row-class-name="rowClass"
        @row-click="openRow"
      >
        <el-table-column prop="id" label="ID" width="112" class-name="mono muted" />
        <el-table-column label="严重度" width="86">
          <template #default="{ row }">
            <el-tag size="small" :type="sevType(row.severity)" :effect="row.severity === 'P0' ? 'dark' : 'plain'">
              {{ row.severity }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="module" label="模块" width="104" show-overflow-tooltip />
        <el-table-column prop="title" label="标题" min-width="300" show-overflow-tooltip />
        <el-table-column label="承接角色" width="104">
          <template #default="{ row }">
            <el-tag size="small" effect="plain" :type="row.assignee_role === role ? 'primary' : 'info'">
              {{ roleLabelOf(row.assignee_role) }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="状态" width="104">
          <template #default="{ row }">
            <el-tag size="small" :type="STATUS_TAG[row.__status]" effect="plain">
              {{ STATUS_LABEL[row.__status] || row.__status }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="最近动作" width="170">
          <template #default="{ row }">
            <template v-if="row.__last.at">
              <span class="mono last-at">{{ fmtAt(row.__last.at) }}</span>
              <span class="last-tag">{{ row.__last.label }}</span>
            </template>
            <span v-else class="muted" style="font-size: 12px">未承接</span>
          </template>
        </el-table-column>
        <el-table-column label="操作" width="248">
          <template #default="{ row }">
            <span class="act" @click.stop>
              <el-button
                v-if="row.__status === 'open' && canAck(role)"
                size="small" type="primary" plain
                :disabled="state.offline"
                @click="doAck(row)"
              >认领工单</el-button>
              <el-button
                v-else-if="row.__status === 'acked' && canSubmit(role)"
                size="small" type="primary" plain
                :disabled="state.offline"
                @click="openSubmit(row)"
              >提交修复</el-button>
              <template v-else-if="row.__status === 'submitted' && canVerify(role)">
                <el-button size="small" type="success" plain :disabled="state.offline" @click="openVerify(row)">复验通过</el-button>
                <el-button size="small" type="danger" plain :disabled="state.offline" @click="openReject(row)">退回</el-button>
              </template>
              <el-button
                v-else-if="row.__status === 'rejected' && canVerify(role)"
                size="small" plain
                :disabled="state.offline"
                @click="doReopen(row)"
              >重新开放</el-button>
              <span v-else class="muted" style="font-size: 12px">{{ actHint(row) }}</span>
            </span>
          </template>
        </el-table-column>
        <template #empty>
          <EmptyState
            :title="state.offline ? '内置示例没有工单' : '没有符合条件的工单'"
            :desc="state.offline ? '离线演示数据为空；恢复后端后刷新即可加载真实工单' : '清空筛选条件，或确认当前 token 的项目边界'"
          />
        </template>
      </el-table>

      <div class="row pager">
        <span class="hint">
          已加载 {{ state.items.length }} 条 · {{ state.next_cursor ? '还有下一页（next_cursor）' : '已到末页' }}
          · 分页只用游标，不使用 offset
        </span>
        <span class="spacer"></span>
        <el-button
          v-if="state.next_cursor"
          size="small" type="primary" plain
          :loading="state.loading"
          :disabled="state.offline"
          @click="loadMore"
        >加载更多</el-button>
      </div>

      <div class="hint" style="margin-top: 10px">
        状态机：open → acked → submitted → verified；submitted 被退回后为 rejected，可重新开放回 open。
        状态与时间线由后端落库（order_event + audit_event），刷新后不会回到初始状态。
      </div>
    </div>

    <!-- 工单详情抽屉 -->
    <el-drawer v-model="drawer" :title="drawerTitle" size="760px">
      <template v-if="current">
        <div class="row detail-tags">
          <el-tag size="small" :type="sevType(current.severity)" :effect="current.severity === 'P0' ? 'dark' : 'plain'">
            {{ current.severity }}
          </el-tag>
          <el-tag size="small" :type="STATUS_TAG[current.__status]" effect="plain">
            {{ STATUS_LABEL[current.__status] }}
          </el-tag>
          <el-tag size="small" effect="plain" type="info">{{ current.module }}</el-tag>
          <el-tag size="small" effect="plain">承接：{{ roleLabelOf(current.assignee_role) }}</el-tag>
          <el-tag v-if="current.blocking" size="small" type="danger" effect="dark">阻断</el-tag>
          <span class="spacer"></span>
          <span class="mono muted" style="font-size: 12px">{{ current.id }}</span>
        </div>

        <div class="policy small">
          <el-icon :size="14"><InfoFilled /></el-icon>
          <span class="policy-text">提交 ≠ 通过：submitted 只代表改了，verified 才代表能算</span>
        </div>

        <!-- 完整字段 -->
        <div class="sec">工单字段</div>
        <div class="kv">
          <div class="kv-k">标题</div>
          <div class="kv-v">{{ current.title }}</div>
          <div class="kv-k">复现命令</div>
          <div class="kv-v">
            <div v-if="!current.reproduce.length" class="muted">（没有复现命令：无法复跑，也不能算复验通过）</div>
            <div v-for="(cmd, i) in current.reproduce" :key="i" class="cmd-row">
              <pre class="cmd mono">{{ cmd }}</pre>
              <el-button size="small" text type="primary" class="copy-btn" @click="copyText(cmd, '复现命令')">
                <el-icon><DocumentCopy /></el-icon>复制
              </el-button>
            </div>
            <el-button
              v-if="current.reproduce.length > 1"
              size="small" text type="primary" style="margin-top: 4px"
              @click="copyText(current.reproduce.join('\n'), '全部复现命令')"
            >复制全部（{{ current.reproduce.length }} 条）</el-button>
          </div>
          <div class="kv-k">实际</div>
          <div class="kv-v actual">{{ current.actual || '—' }}</div>
          <div class="kv-k">期望</div>
          <div class="kv-v expected">{{ current.expected || '—' }}</div>
          <div class="kv-k">备注</div>
          <div class="kv-v">{{ current.note || '—' }}</div>
          <div class="kv-k">数据源</div>
          <div class="kv-v mono" style="font-size: 12px">
            <template v-if="state.offline">web/src/data/work-orders.json · 内置示例（只读）</template>
            <template v-else>后端 GET /api/v1/orders/{{ current.id }} · {{ current.project }}</template>
          </div>
        </div>

        <!-- 验收判据 -->
        <div class="sec">验收判据（只读）</div>
        <div v-if="current.acceptance.length" class="checklist">
          <div v-for="(a, i) in current.acceptance" :key="i" class="check-item">
            <el-checkbox :model-value="false" disabled />
            <span class="check-text">{{ a }}</span>
          </div>
        </div>
        <div v-else class="muted">（没有验收判据：该工单不能判通过）</div>

        <!-- 交单必附证据 -->
        <div class="sec">交单必附证据</div>
        <ol v-if="current.evidence_required.length" class="ev-list">
          <li v-for="(e, i) in current.evidence_required" :key="i">{{ e }}</li>
        </ol>
        <div v-else class="muted">（未声明必附证据）</div>

        <!-- 提交记录时间线（来自 order_event） -->
        <div class="sec">提交记录</div>
        <el-timeline v-if="timeline.length">
          <el-timeline-item
            v-for="e in timeline"
            :key="e.key"
            :timestamp="fmtAt(e.at)"
            placement="top"
            :type="e.type"
            :hollow="e.type === 'info'"
          >
            <div class="row" style="gap: 6px; flex-wrap: wrap">
              <b class="tl-title">{{ e.title }}</b>
              <el-tag size="small" effect="plain">{{ e.by }}</el-tag>
            </div>
            <div v-if="e.note" class="tl-note">{{ e.note }}</div>
            <div v-if="e.submit" class="tl-submit">
              <div class="tl-line"><span class="tl-k">before</span><span class="mono">{{ e.submit.before }}</span></div>
              <div class="tl-line"><span class="tl-k">after</span><span class="mono">{{ e.submit.after }}</span></div>
              <div class="tl-line"><span class="tl-k">command</span><span class="mono">{{ e.submit.command }}</span></div>
              <div class="tl-line"><span class="tl-k">evidenceSha</span><span class="mono">{{ e.submit.evidenceSha }}</span></div>
            </div>
          </el-timeline-item>
        </el-timeline>
        <div v-else class="muted">还没有提交记录：认领 → 提交修复后，这里会出现证据时间线。</div>

        <div v-if="current.__status === 'submitted'" class="wait-box">
          <el-icon><Clock /></el-icon>
          <span>当前是 submitted：只代表“改了”，还没有复验。验收方用同一命令复跑后才可能变 verified。</span>
        </div>
      </template>

      <template #footer>
        <div class="drawer-foot">
          <span class="hint">{{ footHint }}</span>
          <span class="spacer"></span>
          <template v-if="current">
            <el-button
              v-if="current.__status === 'open' && canAck(role)"
              type="primary" size="small" :disabled="state.offline" @click="doAck(current)"
            >认领工单</el-button>
            <el-button
              v-if="current.__status === 'acked' && canSubmit(role)"
              type="primary" size="small" :disabled="state.offline" @click="openSubmit(current)"
            >提交修复</el-button>
            <template v-if="current.__status === 'submitted' && canVerify(role)">
              <el-button type="success" size="small" :disabled="state.offline" @click="openVerify(current)">复验通过</el-button>
              <el-button type="danger" plain size="small" :disabled="state.offline" @click="openReject(current)">退回</el-button>
            </template>
            <el-button
              v-if="current.__status === 'rejected' && canVerify(role)"
              size="small" :disabled="state.offline" @click="doReopen(current)"
            >重新开放</el-button>
            <el-tag v-if="role === 'client'" size="small" type="info" effect="plain">甲方只读：无操作按钮</el-tag>
            <el-tag v-if="state.offline" size="small" type="warning" effect="plain">离线只读：写操作已禁用</el-tag>
          </template>
          <el-button size="small" @click="drawer = false">关闭</el-button>
        </div>
      </template>
    </el-drawer>

    <!-- 提交修复 -->
    <el-dialog v-model="submitDlg" title="提交修复证据" width="680px" :close-on-click-modal="false">
      <el-alert
        type="info" :closable="false" show-icon style="margin-bottom: 12px"
        title="提交 ≠ 通过：提交后只进入 submitted，验收方用同一命令复跑通过才变 verified"
      />
      <div v-if="submitTarget" class="dlg-order">
        <span class="mono">{{ submitTarget.id }}</span>
        <span class="dlg-title">{{ submitTarget.title }}</span>
      </div>
      <el-alert
        v-if="submitErr.length" type="error" :closable="false" show-icon style="margin-bottom: 12px"
        :title="'提交被拒绝：' + submitErr.join('；')"
      />
      <el-form label-position="top" @submit.prevent>
        <el-form-item label="before（修复前输出/响应，必填）">
          <el-input v-model="submitForm.before" type="textarea" :rows="2" placeholder="贴原始输出：例如 JSON 注册返回 用户名至少 2 个字符" />
        </el-form-item>
        <el-form-item label="after（修复后输出/响应，必填）">
          <el-input v-model="submitForm.after" type="textarea" :rows="2" placeholder="同一条命令复跑后的输出" />
        </el-form-item>
        <el-form-item label="command（可复跑的执行命令，必填）">
          <el-input v-model="submitForm.command" type="textarea" :rows="2" class="mono-input" placeholder="验收方会用这条命令复跑，不要只写描述" />
        </el-form-item>
        <el-form-item label="evidence_sha（证据文件 SHA256，必填，64 位 hex）">
          <el-input v-model="submitForm.evidenceSha" placeholder="64 位十六进制 SHA256，例如 9f2c…（服务端会校验证据是否存在）" />
          <div v-if="submitForm.evidenceSha && !shaOk" class="sha-hint">
            格式不符：必须正好 64 位十六进制（0-9 / a-f，区分大小写不敏感）
          </div>
        </el-form-item>
        <el-form-item label="note（补充说明，可选）">
          <el-input v-model="submitForm.note" type="textarea" :rows="2" placeholder="改了哪些文件、为什么这样改" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="submitDlg = false">取消</el-button>
        <el-button type="primary" size="small" :disabled="state.offline" @click="doSubmit">提交（转 submitted）</el-button>
      </template>
    </el-dialog>

    <!-- 复验通过 -->
    <el-dialog v-model="verifyDlg" title="复验通过" width="520px" :close-on-click-modal="false">
      <el-alert
        type="success" :closable="false" show-icon style="margin-bottom: 12px"
        title="只有用提交里的同一条命令复跑通过，才能置为 verified"
      />
      <div v-if="verifyTarget" class="dlg-order">
        <span class="mono">{{ verifyTarget.id }}</span>
        <span class="dlg-title">{{ verifyTarget.title }}</span>
      </div>
      <el-form label-position="top">
        <el-form-item label="复验说明（可选：复跑了哪条命令、看到什么）">
          <el-input v-model="verifyNote" type="textarea" :rows="3" placeholder="例如：用提交的 curl 复跑，两次都返回 ok:true" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="verifyDlg = false">取消</el-button>
        <el-button type="success" size="small" :disabled="state.offline" @click="doVerify">确认通过（转 verified）</el-button>
      </template>
    </el-dialog>

    <!-- 退回 -->
    <el-dialog v-model="rejectDlg" title="退回工单" width="520px" :close-on-click-modal="false">
      <div v-if="rejectTarget" class="dlg-order">
        <span class="mono">{{ rejectTarget.id }}</span>
        <span class="dlg-title">{{ rejectTarget.title }}</span>
      </div>
      <el-alert
        v-if="rejectErr" type="error" :closable="false" show-icon style="margin-bottom: 12px"
        :title="rejectErr"
      />
      <el-form label-position="top">
        <el-form-item label="退回原因（必填：开发需要知道改什么）">
          <el-input v-model="rejectReason" type="textarea" :rows="3" placeholder="例如：只贴了 after，没有 before；命令不可复跑" />
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button size="small" @click="rejectDlg = false">取消</el-button>
        <el-button type="danger" size="small" :disabled="state.offline" @click="doReject">退回（转 rejected）</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, onMounted, reactive, ref } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import { app, effectiveRole, logAudit, notify } from '@/stores/app'
import { session } from '@/auth/session'
import { currentProjectId } from '@/stores/workspace'
import { workspace } from '@/stores/workspace'
import {
  ROLE_LABEL,
  STATUSES,
  STATUS_LABEL,
  STATUS_TAG,
  ack,
  canAck,
  canReject,
  canSubmit,
  canVerify,
  lastActionOf,
  loadOrder,
  loadOrders,
  orderState,
  orderStats,
  recordOf,
  reject,
  reopen,
  submit,
  verify,
} from '@/stores/orders'

// 响应式 store（items / next_cursor / loading / offline / error）
const state = orderState
const stats = orderStats

// ---------- 角色、项目、后端状态 ----------
const role = computed(() => effectiveRole.value || '')
const roleLabel = computed(() => ROLE_LABEL[role.value] || role.value || '未登录')
const userName = computed(() => session.user?.name || session.user?.username || '未署名')
// 项目来自服务端项目列表；为空表示没有可访问项目（不要退化成演示项目）
const project = computed(() => state.project || currentProjectId(app.project) || '')
const projectOptions = computed(() => workspace.projects || [])
function switchProject(id) {
  app.project = id
  load()
}

function roleLabelOf(r) {
  return ROLE_LABEL[r] || r || '—'
}

function sevType(sev) {
  return sev === 'P0' ? 'danger' : sev === 'P1' ? 'warning' : 'info'
}

/** 服务端时间是 ISO8601（UTC）；列表/时间线按本地时区显示，便于人读 */
function fmtAt(v) {
  const s = String(v || '')
  if (!s) return ''
  const d = new Date(s)
  if (Number.isNaN(d.getTime())) return s
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

/** 后端错误统一展示：error + fixes[0]（不吞错） */
function errText(r) {
  const fixes = Array.isArray(r?.fixes) ? r.fixes.filter(Boolean) : []
  return [r?.error || '操作失败', fixes[0]].filter(Boolean).join(' · ')
}

function showError(r) {
  ElMessage.error(errText(r))
  return errText(r)
}

// ---------- 列表加载（游标分页） ----------
const fStatus = ref('')
const fSeverity = ref('')
const fAssignee = ref('')
const hasFilter = computed(() => !!(fStatus.value || fSeverity.value || fAssignee.value))
const loadFixes = ref([])

function unique(list) {
  return [...new Set(list.filter(Boolean))]
}

const severityOptions = computed(() => unique(['P0', 'P1', 'P2', 'P3', ...state.items.map((o) => o.severity)]))
const roleOptions = computed(() => unique(['dev', 'wb', 'bb', 'qs', 'admin', ...state.items.map((o) => o.assignee_role)]))

function queryParams(cursor = '') {
  return {
    project: project.value,
    status: fStatus.value,
    assignee: fAssignee.value,
    cursor,
  }
}

async function reload() {
  const r = await loadOrders(queryParams(''))
  loadFixes.value = r.ok ? [] : (r.fixes || [])
  if (!r.ok) ElMessage.error(errText(r))
}

async function loadMore() {
  if (!state.next_cursor) return
  const r = await loadOrders(queryParams(state.next_cursor))
  loadFixes.value = r.ok ? [] : (r.fixes || [])
  if (!r.ok) ElMessage.error(errText(r))
}

function resetFilters() {
  fStatus.value = ''
  fSeverity.value = ''
  fAssignee.value = ''
  reload()
}

onMounted(reload)

/** 每行附加状态与最近动作（状态来自后端数据） */
const rows = computed(() =>
  state.items.map((o) => ({
    ...o,
    __status: o.status,
    __last: lastActionOf(o.id),
  })),
)

const filtered = computed(() =>
  rows.value.filter((r) => {
    if (fStatus.value && r.__status !== fStatus.value) return false
    if (fSeverity.value && r.severity !== fSeverity.value) return false
    if (fAssignee.value && r.assignee_role !== fAssignee.value) return false
    return true
  }),
)

function rowClass({ row }) {
  return row.__status === 'verified' ? 'row-done' : row.__status === 'rejected' ? 'row-rejected' : ''
}

/** 无权限/离线时操作列的解释文案，避免“空白按钮” */
function actHint(row) {
  if (state.offline) return '只读演示：写操作已禁用'
  if (role.value === 'client') return '甲方只读'
  if (row.__status === 'open') return '仅开发/白盒/黑盒可认领'
  if (row.__status === 'acked') return '等待承接方提交'
  if (row.__status === 'submitted') return row.assignee_role === role.value ? '等待验收方复验' : '仅 qs/admin 可复验'
  if (row.__status === 'rejected') return '待验收方重新开放'
  return '—'
}

// ---------- 抽屉 ----------
const drawer = ref(false)
const openId = ref('')
const current = computed(() => rows.value.find((r) => r.id === openId.value) || null)
const drawerTitle = computed(() => (current.value ? `${current.value.id} · ${current.value.module}` : '工单详情'))

async function openRow(row) {
  openId.value = row.id
  drawer.value = true
  // 列表接口不含事件流：打开抽屉时补 GET /orders/{id}，拿到 submits/verifies 时间线
  if (state.offline) return
  const r = await loadOrder(row.id)
  if (!r.ok) ElMessage.error(errText(r))
}

const footHint = computed(() => {
  if (!current.value) return ''
  if (state.offline) return '后端不可用：只读演示，写操作已禁用'
  if (role.value === 'client') return '甲方只读：可查看与复制命令，不能修改工单状态'
  const st = current.value.__status
  if (st === 'open') return '认领后状态转 acked（记录认领人与时间）'
  if (st === 'acked') return '提交修复需 before / after / command / evidence_sha（64 hex）'
  if (st === 'submitted') return '复验通过 → verified；退回 → rejected（原因必填）'
  if (st === 'verified') return '已闭环：验收方复跑通过，才算「能算」'
  return '已退回：重新开放后可再次认领'
})

// 提交记录时间线（认领 / 提交 / 复验 / 退回 / 重开；来自 order_event）
const timeline = computed(() => {
  const c = current.value
  if (!c) return []
  const rec = recordOf(c.id)
  if (!rec) return []
  const out = []
  if (rec.ackAt) {
    out.push({ key: 'ack', at: rec.ackAt, type: 'info', by: rec.ackBy || '—', title: '认领工单（open → acked）' })
  }
  rec.submits.forEach((s, i) => {
    out.push({
      key: 's' + i,
      at: s.at,
      type: 'primary',
      by: s.by,
      title: '提交修复（acked → submitted）',
      note: s.note,
      submit: s,
    })
  })
  rec.verifies.forEach((v, i) => {
    const type = v.result === 'rejected' ? 'danger' : v.result === 'reopened' ? 'warning' : 'success'
    const title =
      v.result === 'rejected'
        ? '退回（submitted → rejected）'
        : v.result === 'reopened'
          ? '重新开放（rejected → open）'
          : '复验通过（submitted → verified）'
    out.push({ key: 'v' + i, at: v.at, type, by: v.by, title, note: v.note })
  })
  out.sort((a, b) => String(b.at).localeCompare(String(a.at)))
  return out
})

// ---------- 复制 ----------
async function copyText(text, label = '内容') {
  const val = String(text || '')
  if (!val) return ElMessage.warning('没有可复制的内容')
  try {
    if (navigator.clipboard?.writeText) {
      await navigator.clipboard.writeText(val)
      return ElMessage.success(`已复制${label}`)
    }
  } catch {
    /* 无剪贴板权限：退回 execCommand */
  }
  try {
    const ta = document.createElement('textarea')
    ta.value = val
    ta.style.position = 'fixed'
    ta.style.opacity = '0'
    document.body.appendChild(ta)
    ta.select()
    const ok = document.execCommand('copy')
    document.body.removeChild(ta)
    ok ? ElMessage.success(`已复制${label}`) : ElMessage.warning('复制失败，请手动选择文本')
  } catch {
    ElMessage.warning('复制失败，请手动选择文本')
  }
}

// ---------- 认领 ----------
async function doAck(row) {
  if (state.offline) return ElMessage.warning('后端不可用：当前为只读演示，写操作已禁用')
  const r = await ack(row.id)
  if (!r.ok) {
    showError(r)
    return
  }
  ElMessage.success(`已认领 ${row.id}：状态 acked，等待提交修复证据`)
  logAudit('认领工单', row.id, `open → acked · 承接人 ${userName.value}`)
  notify(`工单 ${row.id} 已认领`, 'info', '状态 acked：下一步提交 before/after/命令/证据哈希', '/orders')
}

// ---------- 提交修复 ----------
const submitDlg = ref(false)
const submitTarget = ref(null)
const submitErr = ref([])
const submitForm = reactive({ before: '', after: '', command: '', evidenceSha: '', note: '' })
const SHA_RE = /^[0-9a-fA-F]{64}$/
const shaOk = computed(() => SHA_RE.test(submitForm.evidenceSha.trim()))

function openSubmit(row) {
  if (state.offline) {
    ElMessage.warning('后端不可用：当前为只读演示，写操作已禁用')
    return
  }
  if (!canSubmit(role.value)) {
    ElMessage.warning(role.value === 'client' ? '甲方只读，不能提交' : '当前角色不能提交修复')
    return
  }
  if (row.__status !== 'acked') {
    ElMessage.warning('只有「已承接」的工单可以提交修复')
    return
  }
  submitTarget.value = row
  submitErr.value = []
  submitForm.before = ''
  submitForm.after = ''
  // 预填第一条复现命令：验收方会用它复跑，减少“命令不可复跑”
  submitForm.command = row.reproduce[0] || ''
  submitForm.evidenceSha = ''
  submitForm.note = ''
  submitDlg.value = true
}

async function doSubmit() {
  const t = submitTarget.value
  if (!t) return

  // 前端先拦：四项必填 + evidence_sha 必须 64 位 hex（服务端仍会校验证据存在性）
  const sha = submitForm.evidenceSha.trim()
  const problems = []
  if (!submitForm.before.trim()) problems.push('缺少 before（修复前输出/响应）')
  if (!submitForm.after.trim()) problems.push('缺少 after（修复后输出/响应）')
  if (!submitForm.command.trim()) problems.push('缺少 command（可复跑的执行命令）')
  if (!sha) problems.push('缺少 evidence_sha（64 位 hex 证据哈希）')
  else if (!SHA_RE.test(sha)) problems.push('evidence_sha 必须是 64 位十六进制（0-9 / a-f）')
  if (problems.length) {
    submitErr.value = problems
    ElMessage.error(problems[0])
    return
  }

  const r = await submit(t.id, {
    before: submitForm.before,
    after: submitForm.after,
    command: submitForm.command,
    evidence_sha: sha,
    note: submitForm.note,
  })
  if (!r.ok) {
    submitErr.value = [r.error, ...(r.fixes || [])].filter(Boolean)
    ElMessage.error(errText(r))
    return
  }

  submitErr.value = []
  submitDlg.value = false
  ElMessage.success(`已提交 ${t.id}：状态 submitted（只代表改了，等待复验）`)
  logAudit('提交修复证据', t.id, 'acked → submitted · 含 before/after/command/evidence_sha')
  notify(`工单 ${t.id} 已提交修复`, 'warning', 'submitted 未通过：等验收方用同一命令复跑', '/orders')
}

// ---------- 复验 ----------
const verifyDlg = ref(false)
const verifyTarget = ref(null)
const verifyNote = ref('')

function openVerify(row) {
  if (state.offline) {
    ElMessage.warning('后端不可用：当前为只读演示，写操作已禁用')
    return
  }
  if (!canVerify(role.value)) {
    ElMessage.warning('只有验收方（qs）或管理员可以复验')
    return
  }
  if (row.__status !== 'submitted') {
    ElMessage.warning('只有「待复验」的工单可以复验')
    return
  }
  verifyTarget.value = row
  verifyNote.value = ''
  verifyDlg.value = true
}

async function doVerify() {
  const t = verifyTarget.value
  if (!t) return
  const r = await verify(t.id, 'verified', verifyNote.value)
  if (!r.ok) {
    showError(r)
    return
  }
  verifyDlg.value = false
  ElMessage.success(`复验通过 ${t.id}：状态 verified，可以算`)
  logAudit('复验通过', t.id, 'submitted → verified · 用提交命令复跑通过')
  notify(`工单 ${t.id} 复验通过`, 'success', 'verified 才代表能算', '/orders')
}

// ---------- 退回 / 重新开放 ----------
const rejectDlg = ref(false)
const rejectTarget = ref(null)
const rejectReason = ref('')
const rejectErr = ref('')

function openReject(row) {
  if (state.offline) {
    ElMessage.warning('后端不可用：当前为只读演示，写操作已禁用')
    return
  }
  if (!canReject(role.value)) {
    ElMessage.warning('只有验收方（qs）或管理员可以退回')
    return
  }
  if (row.__status !== 'submitted') {
    ElMessage.warning('只有「待复验」的工单可以退回')
    return
  }
  rejectTarget.value = row
  rejectReason.value = ''
  rejectErr.value = ''
  rejectDlg.value = true
}

async function doReject() {
  const t = rejectTarget.value
  if (!t) return
  if (!rejectReason.value.trim()) {
    rejectErr.value = '退回必须填写原因（否则开发不知道改什么）'
    ElMessage.error(rejectErr.value)
    return
  }
  const r = await reject(t.id, { reason: rejectReason.value })
  if (!r.ok) {
    rejectErr.value = errText(r)
    ElMessage.error(rejectErr.value)
    return
  }
  rejectDlg.value = false
  ElMessage.success(`已退回 ${t.id}：状态 rejected，需重新开放后再认领`)
  logAudit('退回工单', t.id, 'submitted → rejected · ' + rejectReason.value.trim())
  notify(`工单 ${t.id} 被退回`, 'danger', '必须补证据后重新开放', '/orders')
}

async function doReopen(row) {
  if (state.offline) return ElMessage.warning('后端不可用：当前为只读演示，写操作已禁用')
  if (!canReject(role.value)) return
  try {
    await ElMessageBox.confirm('重新开放后状态回到 open，需要重新认领并提交证据。确认继续？', '重新开放工单', {
      type: 'warning',
      confirmButtonText: '重新开放',
      cancelButtonText: '取消',
    })
  } catch {
    return
  }
  const r = await reopen(row.id, '验收方重新开放，可再次认领')
  if (!r.ok) {
    showError(r)
    return
  }
  ElMessage.success(`${row.id} 已重新开放：状态 open`)
  logAudit('重新开放工单', row.id, 'rejected → open')
  notify(`工单 ${row.id} 已重新开放`, 'warning', '可再次认领', '/orders')
}
</script>

<style scoped>
/* 离线提示条：页面最顶部，先于一切内容 */
.offline-bar {
  margin-bottom: 12px;
}
.err-bar {
  margin-bottom: 12px;
}
.statusline {
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-bottom: 12px;
  padding: 8px 12px;
  border: 1px dashed var(--ah-border);
  border-radius: 8px;
  background: #f8fafc;
}
/* 政策句：高点位强调，不让“提交=通过”的误解发生 */
.policy {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-bottom: 14px;
  padding: 10px 14px;
  border: 1px solid #bfdbfe;
  border-left: 3px solid #2563eb;
  border-radius: 8px;
  background: #eff6ff;
  color: #1e40af;
}
.policy .policy-text {
  font-size: 14px;
  font-weight: 700;
  letter-spacing: 0.2px;
}
.policy .policy-side {
  margin-left: auto;
  font-size: 12px;
  color: #1d4ed8;
  opacity: 0.85;
}
.policy.small {
  margin: 10px 0 4px;
  padding: 7px 12px;
}
.policy.small .policy-text {
  font-size: 12.5px;
}
.stats {
  margin-bottom: 14px;
}
.stats .kpi .f {
  min-height: 18px;
}
.filters {
  margin-bottom: 10px;
  flex-wrap: wrap;
}
.orders-table :deep(.el-table__row) {
  cursor: pointer;
}
.orders-table :deep(.row-done) {
  background: #f7fef9;
}
.orders-table :deep(.row-rejected) {
  background: #fffafa;
}
.last-at {
  font-size: 12px;
  color: var(--ah-text-2);
}
.last-tag {
  margin-left: 5px;
  font-size: 11px;
  color: var(--ah-text-3);
}
.act {
  display: inline-flex;
  gap: 4px;
  flex-wrap: wrap;
  align-items: center;
}
.act :deep(.el-button + .el-button) {
  margin-left: 0;
}
.pager {
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-top: 10px;
  padding-top: 10px;
  border-top: 1px solid var(--ah-border);
}
.sha-hint {
  margin-top: 4px;
  font-size: 12px;
  color: #b91c1c;
}

/* 抽屉 */
.detail-tags {
  flex-wrap: wrap;
  margin-bottom: 4px;
}
.sec {
  font-size: 13px;
  font-weight: 600;
  margin: 18px 0 8px;
  padding-left: 8px;
  border-left: 3px solid var(--ah-primary);
}
.kv {
  display: grid;
  grid-template-columns: 92px minmax(0, 1fr);
  gap: 8px 12px;
  font-size: 13px;
  line-height: 1.65;
}
.kv-k {
  color: var(--ah-text-3);
  font-size: 12px;
  padding-top: 2px;
}
.kv-v {
  min-width: 0;
  overflow-wrap: anywhere;
}
.kv-v.actual {
  color: #b91c1c;
}
.kv-v.expected {
  color: #15803d;
}
.cmd-row {
  display: flex;
  align-items: flex-start;
  gap: 6px;
  margin-bottom: 6px;
}
.cmd {
  flex: 1;
  min-width: 0;
  margin: 0;
  padding: 8px 10px;
  border: 1px solid var(--ah-border);
  border-radius: 6px;
  background: #0f172a;
  color: #e2e8f0;
  font-size: 12px;
  line-height: 1.6;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}
.copy-btn {
  flex: 0 0 auto;
}
.checklist {
  display: flex;
  flex-direction: column;
  gap: 2px;
}
.check-item {
  display: flex;
  align-items: flex-start;
  gap: 6px;
}
.check-item :deep(.el-checkbox) {
  height: auto;
  margin-right: 0;
}
.check-text {
  font-size: 13px;
  line-height: 1.7;
  padding-top: 3px;
}
.ev-list {
  margin: 0;
  padding-left: 22px;
  font-size: 13px;
  line-height: 1.9;
  color: var(--ah-text-2);
}
.tl-title {
  font-size: 13px;
}
.tl-note {
  margin-top: 4px;
  font-size: 12.5px;
  color: var(--ah-text-2);
  line-height: 1.7;
  overflow-wrap: anywhere;
}
.tl-submit {
  margin-top: 6px;
  padding: 8px 10px;
  border: 1px dashed var(--ah-border);
  border-radius: 6px;
  background: #fafbfd;
}
.tl-line {
  display: flex;
  gap: 8px;
  font-size: 12px;
  line-height: 1.7;
  overflow-wrap: anywhere;
}
.tl-k {
  flex: 0 0 82px;
  color: var(--ah-text-3);
}
.tl-line .mono {
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}
.wait-box {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-top: 16px;
  padding: 10px 12px;
  border: 1px solid #fcd34d;
  border-radius: 8px;
  background: #fffbeb;
  color: #b45309;
  font-size: 12.5px;
  line-height: 1.7;
}
.drawer-foot {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  width: 100%;
}
.dlg-order {
  display: flex;
  gap: 8px;
  align-items: baseline;
  margin-bottom: 10px;
  padding: 8px 10px;
  border: 1px solid var(--ah-border);
  border-radius: 6px;
  background: #f8fafc;
  font-size: 12.5px;
}
.dlg-title {
  color: var(--ah-text-2);
  overflow-wrap: anywhere;
}
.mono-input :deep(.el-textarea__inner) {
  font-family: Consolas, "Courier New", monospace;
  font-size: 12px;
}

@media (max-width: 1100px) {
  .stats {
    grid-template-columns: repeat(3, minmax(0, 1fr));
  }
}
@media (max-width: 900px) {
  .stats {
    grid-template-columns: repeat(2, minmax(0, 1fr));
  }
  .policy .policy-side {
    margin-left: 0;
  }
}
</style>
