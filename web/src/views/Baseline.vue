<template>
  <div class="baseline-page">
    <el-alert
      v-if="source.usingFallback"
      class="source-alert"
      type="warning"
      :closable="false"
      show-icon
      title="未读取到有效的 web/src/data/form-baseline.json：当前使用内置兜底示例，页面行为与接口不变；真实文件生成后自动切换。"
      description="兜底数据仅用于保证页面不白屏，不代表正式形态基线；请以 docs/形态基线 与生成脚本为准。"
    />

    <div class="card">
      <div class="card-h">
        <b>形态基线（Form Baseline）</b>
        <span class="sub">{{ forms.length }} 个形态 · {{ allItems.length }} 条基线项 · 数据源 {{ source.file }}</span>
        <span class="right">
          <el-tag size="small" :type="source.usingFallback ? 'warning' : 'success'" effect="plain">
            {{ source.usingFallback ? '内置兜底' : '真实数据' }}
          </el-tag>
        </span>
      </div>

      <div class="doctrine">
        这类项不是"高级功能"，是形态天生该有的；缺失即缺口，不能因为需求没写就不算
      </div>

      <div class="filters">
        <el-radio-group v-model="activeForm" @change="onFormChange">
          <el-radio-button v-for="f in forms" :key="f" :value="f">{{ f }}</el-radio-button>
        </el-radio-group>
        <span class="spacer"></span>
        <el-select v-model="levelFilter" style="width: 118px" aria-label="级别筛选">
          <el-option label="全部级别" value="all" />
          <el-option label="必备" value="必备" />
          <el-option label="推荐" value="推荐" />
          <el-option label="可选" value="可选" />
        </el-select>
        <el-input v-model="keyword" clearable placeholder="搜索 ID / 名称 / 为什么 / 判据" style="width: 260px">
          <template #prefix><el-icon><Search /></el-icon></template>
        </el-input>
      </div>

      <div class="stat-row">
        <el-tag size="small" effect="plain">共 {{ formItems.length }} 项</el-tag>
        <el-tag size="small" type="danger" effect="plain">必备 {{ levelCount('必备') }}</el-tag>
        <el-tag size="small" type="warning" effect="plain">推荐 {{ levelCount('推荐') }}</el-tag>
        <el-tag size="small" type="info" effect="plain">可选 {{ levelCount('可选') }}</el-tag>
        <span class="hint">当前筛选后 {{ filteredItems.length }} 项 · 点击行查看判据与证据要求</span>
      </div>

      <el-table
        :data="filteredItems"
        size="small"
        border
        stripe
        :max-height="380"
        class="baseline-table"
        row-class-name="baseline-row"
        @row-click="openDetail"
      >
        <el-table-column prop="id" label="ID" width="94" />
        <el-table-column prop="form" label="形态" width="118" show-overflow-tooltip />
        <el-table-column prop="name" label="基线项" min-width="180" show-overflow-tooltip />
        <el-table-column prop="why" label="为什么必须有" min-width="240" show-overflow-tooltip />
        <el-table-column prop="judge" label="判据" min-width="230" show-overflow-tooltip />
        <el-table-column prop="evidence" label="证据要求" min-width="190" show-overflow-tooltip />
        <el-table-column label="级别" width="76" align="center">
          <template #default="{ row }">
            <el-tag size="small" :type="levelType(row.level)" effect="plain">{{ row.level }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="默认" width="62" align="center">
          <template #default="{ row }">
            <el-tag v-if="row.default" size="small" type="success" effect="plain">是</el-tag>
            <span v-else class="muted">—</span>
          </template>
        </el-table-column>
        <template #empty>
          <div class="state-box">
            <div>当前筛选下没有基线项</div>
            <div class="state-hint">可清空搜索或切换级别 / 形态；若是数据文件缺失，页面会自动降级为内置示例。</div>
          </div>
        </template>
      </el-table>
    </div>

    <div class="card gap-card">
      <div class="card-h">
        <b>本项目缺失项</b>
        <span class="sub">读当前项目已勾选的形态基线，列出未勾选项</span>
        <span class="right">
          <el-select
            v-model="projectId"
            size="small"
            style="width: 260px"
            placeholder="选择项目"
            :disabled="!projects.length"
          >
            <el-option v-for="p in projects" :key="p.id" :label="p.name" :value="p.id" />
          </el-select>
        </span>
      </div>

      <template v-if="currentProject">
        <div class="gap-summary">
          <el-tag size="small" effect="plain">形态 {{ coverage.form || '未匹配' }}</el-tag>
          <el-tag size="small" :type="coverage.required ? 'primary' : 'info'" effect="plain">
            已选 {{ coverage.checked }} / {{ coverage.required }}
          </el-tag>
          <el-tag size="small" :type="coverage.missing.length ? 'warning' : 'success'" effect="plain">
            缺失 {{ coverage.missing.length }} 项
          </el-tag>
          <span class="hint">
            登记后写入本机持久化记录（刷新不丢），并进审计；后续可同步到服务端缺口账本。
            <router-link to="/projects" class="link">去项目列表调整基线</router-link>
          </span>
        </div>

        <div v-if="coverage.missing.length" class="gap-list">
          <div v-for="it in coverage.missing" :key="it.id" class="gap-row">
            <div class="gap-main">
              <div class="gap-h">
                <el-tag size="small" :type="levelType(it.level)" effect="plain">{{ it.level }}</el-tag>
                <b>{{ it.name }}</b>
                <span class="mono muted">{{ it.id }}</span>
                <el-tag v-if="registeredIds.has(it.id)" size="small" type="info" effect="plain">已登记</el-tag>
              </div>
              <div class="gap-q"><span class="gap-k">为什么必须有</span>{{ it.why || '数据未提供' }}</div>
              <div class="gap-q"><span class="gap-k">判据</span>{{ it.judge || '数据未提供' }}</div>
            </div>
            <div class="gap-act">
              <el-button
                size="small"
                type="primary"
                plain
                :disabled="!canWrite || registeredIds.has(it.id)"
                :title="canWrite ? '登记为缺口（需填理由）' : '甲方只读：不能登记缺口'"
                @click.stop="registerGap(it)"
              >
                {{ registeredIds.has(it.id) ? '已登记' : '登记为缺口' }}
              </el-button>
            </div>
          </div>
        </div>
        <el-empty v-else description="当前项目没有缺失基线项" :image-size="72" />

        <div v-if="registered.length" class="registered">
          <div class="registered-h">
            已登记基线缺口 · {{ baselineGapStats.open }} 条待处理 / {{ baselineGapStats.total }} 条
          </div>
          <div v-for="r in registered" :key="r.id" class="registered-row">
            <el-tag size="small" type="warning" effect="plain">演示</el-tag>
            <span class="mono muted">{{ r.itemId }}</span>
            <b>{{ r.name }}</b>
            <span class="registered-reason">{{ r.itemId }} · {{ r.reason }}</span>
            <span class="muted registered-at">{{ r.at }}</span>
          </div>
        </div>
      </template>

      <el-empty v-else description="还没有项目：先到「项目与候选」新建项目并勾选形态基线">
        <el-button size="small" type="primary" @click="$router.push('/projects')">去新建项目</el-button>
      </el-empty>
    </div>

    <el-drawer v-model="detailOpen" :title="detail ? `${detail.id} · ${detail.name}` : '基线项详情'" size="620px">
      <template v-if="detail">
        <div class="detail-tags">
          <el-tag size="small" effect="plain">{{ detail.form }}</el-tag>
          <el-tag size="small" :type="levelType(detail.level)" effect="plain">{{ detail.level }}</el-tag>
          <el-tag size="small" :type="detail.default ? 'success' : 'info'" effect="plain">
            {{ detail.default ? '默认勾选' : '默认不勾选' }}
          </el-tag>
          <el-tag v-if="registeredIds.has(detail.id)" size="small" type="warning" effect="plain">已登记缺口</el-tag>
        </div>
        <div class="detail-block">
          <div class="detail-k">基线项</div>
          <div class="detail-v detail-name">{{ detail.name }}</div>
        </div>
        <div class="detail-block">
          <div class="detail-k">为什么必须有</div>
          <div class="detail-v">{{ detail.why || '数据未提供' }}</div>
        </div>
        <div class="detail-block">
          <div class="detail-k">判据</div>
          <div class="detail-v">{{ detail.judge || '数据未提供' }}</div>
        </div>
        <div class="detail-block">
          <div class="detail-k">证据要求</div>
          <div class="detail-v">{{ detail.evidence || '数据未提供' }}</div>
        </div>
        <div class="detail-tip">
          这类项不是"高级功能"，是形态天生该有的；缺失即缺口，不能因为需求没写就不算。
        </div>
      </template>
    </el-drawer>
  </div>
</template>

<script setup>
import { computed, onMounted, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { canWrite, logAudit, notify } from '@/stores/app'
import { addBaselineGap, baselineGapStats, baselineGaps, closeBaselineGap, gapFor, removeBaselineGap } from '@/stores/baselineGaps'
import {
  baselineCoverage, baselineItemsForForm, baselineSource, formBaselineForms,
  resolveProjectBaselineForm, workspace,
} from '@/stores/workspace'

const props = defineProps({ project: { type: String, default: '' } })

const source = baselineSource
const forms = formBaselineForms()
const allItems = forms.flatMap((f) => baselineItemsForForm(f))

const activeForm = ref(forms[0] || '')
const levelFilter = ref('all')
const keyword = ref('')
const formTouched = ref(false)

const formItems = computed(() => baselineItemsForForm(activeForm.value))
const filteredItems = computed(() => {
  const kw = keyword.value.trim().toLowerCase()
  return formItems.value.filter((it) => {
    if (levelFilter.value && levelFilter.value !== 'all' && it.level !== levelFilter.value) return false
    if (!kw) return true
    return [it.id, it.name, it.why, it.judge, it.evidence]
      .join(' ')
      .toLowerCase()
      .includes(kw)
  })
})

function levelCount(level) {
  return formItems.value.filter((it) => it.level === level).length
}

function levelType(level) {
  return level === '必备' ? 'danger' : level === '推荐' ? 'warning' : 'info'
}

function onFormChange() {
  formTouched.value = true
}

// ---------------- 当前项目 + 缺失项 ----------------
const projects = computed(() => workspace.projects)
const projectId = ref('')

const currentProject = computed(
  () => workspace.projects.find((p) => p.id === projectId.value) || null,
)
const coverage = computed(() => (
  currentProject.value
    ? baselineCoverage(currentProject.value)
    : { checked: 0, required: 0, missing: [], form: '' }
))

function pickDefaultProject() {
  const list = workspace.projects
  if (!list.length) {
    projectId.value = ''
    return
  }
  if (projectId.value && list.some((p) => p.id === projectId.value)) return
  if (props.project && list.some((p) => p.id === props.project)) {
    projectId.value = props.project
    return
  }
  projectId.value = list[0].id
}

/** 形态页签默认跟随当前项目的形态；用户手动切换后不再抢焦点 */
function syncFormToProject() {
  if (formTouched.value) return
  const p = currentProject.value
  if (!p) return
  const f = resolveProjectBaselineForm(p)
  if (f && forms.includes(f)) activeForm.value = f
}

onMounted(() => {
  pickDefaultProject()
  syncFormToProject()
})

watch(() => props.project, () => {
  pickDefaultProject()
  syncFormToProject()
})

watch(projectId, () => {
  formTouched.value = false
  syncFormToProject()
})

watch(() => workspace.projects.length, () => {
  pickDefaultProject()
  syncFormToProject()
})

// ---------------- 详情抽屉 ----------------
const detailOpen = ref(false)
const detail = ref(null)

function openDetail(row) {
  if (!row) return
  detail.value = row
  detailOpen.value = true
}

// ---------------- 登记缺口（演示：不落库，只在本页记录 + 审计/消息） ----------------
const registered = computed(() => baselineGaps.list)
const registeredIds = computed(() => new Set(baselineGaps.list.filter((x) => x.status !== '已修复').map((x) => x.itemId)))

async function registerGap(item) {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：不能登记缺口')
    return
  }
  if (!item || registeredIds.value.has(item.id)) return
  let reason = ''
  try {
    const r = await ElMessageBox.prompt(
      `为「${item.name}」登记缺口理由（必填）。理由会写入审计日志，作为报告「缺失 / 未验证」的依据。`,
      '登记为缺口',
      {
        confirmButtonText: '登记',
        cancelButtonText: '取消',
        inputType: 'textarea',
        inputPlaceholder: '例：需求未提，但桌面端卸载残留会导致下一版本升级失败',
        inputValidator: (v) => (v && v.trim().length >= 2) || '理由必填（至少 2 个字）',
      },
    )
    reason = String(r.value || '').trim()
  } catch {
    return
  }
  if (!reason) return
  logAudit('基线缺失登记缺口', item.id, reason)
  notify('基线缺口已登记', 'warning', `${item.id} ${item.name}：${reason}`, '/baseline')
  registered.value.unshift({
    key: `${item.id}@${Date.now()}`,
    itemId: item.id,
    name: item.name,
    form: item.form,
    reason,
    at: new Date().toLocaleString('zh-CN', { hour12: false }),
  })
  ElMessage.success('已登记为缺口（演示，不落库）')
}
</script>

<style scoped>
.baseline-page { display: flex; flex-direction: column; gap: 0; }
.source-alert { margin-bottom: 12px; }
.doctrine {
  margin: 2px 0 12px;
  padding: 9px 12px;
  border-left: 3px solid #e6a23c;
  background: #fff8e6;
  border-radius: 4px;
  font-size: 13px;
  line-height: 1.65;
  color: #8a5a00;
}
.filters { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; margin-bottom: 10px; }
.stat-row { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 8px; }
.stat-row .hint { margin-left: auto; font-size: 11.5px; }
.baseline-table :deep(.baseline-row) { cursor: pointer; }
.baseline-table :deep(.el-table__cell) { vertical-align: top; }
.gap-card { margin-top: 12px; }
.gap-summary { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 8px; }
.gap-summary .hint { font-size: 11.5px; }
.link { color: #2563eb; text-decoration: none; }
.gap-list { max-height: 250px; overflow-y: auto; border-top: 1px solid #eef2f7; padding-right: 4px; }
.gap-row {
  display: flex; align-items: flex-start; gap: 12px;
  padding: 8px 0; border-bottom: 1px dashed #eef2f7;
}
.gap-main { flex: 1; min-width: 0; }
.gap-h { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; font-size: 13px; }
.gap-q { margin-top: 3px; font-size: 12px; line-height: 1.55; color: var(--ah-text-2); }
.gap-k { display: inline-block; min-width: 76px; color: var(--ah-text-3); }
.gap-act { flex: none; padding-top: 2px; }
.registered { margin-top: 10px; padding: 8px 10px; border: 1px dashed #d9e2ef; border-radius: 6px; background: #fafcff; }
.registered-h { font-size: 12px; color: var(--ah-text-2); margin-bottom: 6px; }
.registered-row { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; padding: 3px 0; font-size: 12px; }
.registered-reason { color: var(--ah-text-2); }
.registered-at { margin-left: auto; font-size: 11.5px; }
.detail-tags { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; margin-bottom: 14px; }
.detail-block { margin-bottom: 14px; }
.detail-k { font-size: 12px; color: var(--ah-text-3); margin-bottom: 4px; }
.detail-v { font-size: 13px; line-height: 1.7; color: var(--ah-text); }
.detail-name { font-weight: 600; }
.detail-tip {
  margin-top: 18px; padding: 9px 12px; border-left: 3px solid #e6a23c;
  background: #fff8e6; border-radius: 4px; font-size: 12.5px; line-height: 1.65; color: #8a5a00;
}
.state-box { padding: 20px; text-align: center; color: var(--ah-text-2); font-size: 13px; }
.state-hint { margin-top: 8px; font-size: 11.5px; color: var(--ah-text-3); line-height: 1.6; }
</style>
