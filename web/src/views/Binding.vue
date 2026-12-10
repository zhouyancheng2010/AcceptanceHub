<template>
  <div>

    <div class="card">
      <div class="card-h">
        <b>项目标准绑定</b>
        <span class="sub">包版本 + 裁剪 + 私有条款 → 冻结哈希。所有 AI 读到的是同一份哈希</span>
        <span class="right" style="display: inline-flex; align-items: center; gap: 12px">
          <span class="hint" style="display: inline-flex; align-items: center; gap: 6px; white-space: nowrap">
            <el-switch v-model="app.showCodes" size="small" />
            显示技术编码
          </span>
          <el-tag size="small" :type="frozen ? 'success' : 'warning'" effect="plain">{{ frozen ? '已冻结' : '未冻结' }}</el-tag>
          <el-tooltip v-if="!canWrite" content="甲方只读" placement="bottom">
            <span style="display: inline-flex">
              <el-button size="small" type="primary" disabled>{{ frozen ? '解冻（需变更单）' : '冻结绑定' }}</el-button>
            </span>
          </el-tooltip>
          <el-button v-else size="small" type="primary" @click="toggleFreeze">
            {{ frozen ? '解冻（需变更单）' : '冻结绑定' }}
          </el-button>
        </span>
      </div>
      <el-descriptions :column="4" border size="small">
        <el-descriptions-item label="项目">EngRise 英语备考系统</el-descriptions-item>
        <el-descriptions-item label="绑定哈希"><span class="mono">bf31…9a2c</span></el-descriptions-item>
        <el-descriptions-item label="冻结时间">2026-12-08 15:20</el-descriptions-item>
        <el-descriptions-item label="适用条款">{{ tailored }} / {{ clauses.length }}</el-descriptions-item>
      </el-descriptions>

      <div class="sec-title">绑定的包</div>
      <el-table :data="packRows" size="small">
        <el-table-column prop="name" label="标准包" min-width="220" />
        <el-table-column prop="version" label="版本" width="80" />
        <el-table-column label="类型" width="120">
          <template #default="{ row }">
            <el-tag size="small" :type="row.kind === 'standard' ? '' : 'success'" effect="plain">
              {{ row.kind === 'standard' ? '规范' : '行业矩阵' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column label="来源" width="160">
          <template #default="{ row }">
            <span class="muted">{{ row.id.includes('CUST') ? '客户合同' : row.id.includes('IND') ? '行业常识' : '企业标准' }}</span>
          </template>
        </el-table-column>
        <el-table-column label="操作" width="100">
          <template #default="{ row }">
            <el-button v-if="canWrite" size="small" text type="primary" @click="unbind(row)">解绑</el-button>
            <el-tooltip v-else content="甲方只读" placement="bottom">
              <span><el-button size="small" text type="primary" disabled>解绑</el-button></span>
            </el-tooltip>
          </template>
        </el-table-column>
      </el-table>
    </div>

    <div class="card">
      <div class="card-h">
        <b>裁剪（Tailoring）</b>
        <span class="sub">按模块分组：通用模块可一键套用；逐条回答 适用 / 不适用 / 替代 / 豁免</span>
        <span class="right">
          <el-tooltip content="导出当前裁剪结果（CSV，含补充条款）" placement="bottom">
            <el-button size="small" @click="exportTailor">导出裁剪结果（CSV）</el-button>
          </el-tooltip>
          <el-tooltip v-if="!canWrite" content="甲方只读：允许导出，不允许导入条款" placement="bottom">
            <span style="display: inline-flex">
              <el-button size="small" disabled>导入条款（CSV）</el-button>
            </span>
          </el-tooltip>
          <el-button v-else size="small" @click="openImport">导入条款（CSV）</el-button>
          <el-button v-if="canWrite" size="small" type="primary" @click="applyUniversal">
            一键套用通用模块（{{ universalClauseCount }} 条）
          </el-button>
          <el-button v-if="canWrite" size="small" @click="resetAll">全部重置为待定</el-button>
        </span>
      </div>

      <div class="row" style="margin-bottom: 10px; flex-wrap: wrap">
        <el-tag size="small" effect="plain">条款 {{ clauses.length }}</el-tag>
        <el-tag size="small" type="success" effect="plain">适用 {{ tailored }}</el-tag>
        <el-tag size="small" type="warning" effect="plain">不适用/豁免 {{ exempted }}</el-tag>
        <el-tag size="small" type="info" effect="plain">待定 {{ pending }}</el-tag>
        <span class="spacer"></span>
        <span class="hint">通用模块（账号/权限/数据/运维/交互/性能）每个项目都会有，建议一键套用后再改个别条款</span>
      </div>

      <!-- 模块面包屑：勾选模块 → 下方自动列出该模块条款 -->
      <div class="chip-bar">
        <span
          v-for="g in groups"
          :key="g.module"
          class="chip"
          :class="{ on: selectedModules.includes(g.module) }"
          @click="toggleModule(g.module)"
        >
          <el-icon :size="12"><component :is="selectedModules.includes(g.module) ? 'Check' : 'Plus'" /></el-icon>
          {{ g.module }}
          <b>{{ g.items.length }}</b>
          <em v-if="g.universal">通用</em>
          <span v-if="g.applicable === g.items.length" class="chip-ok">✓</span>
        </span>
      </div>

      <div class="row" style="margin: 10px 0; flex-wrap: wrap">
        <el-button v-if="canWrite" size="small" text @click="selectAllModules">全选模块</el-button>
        <el-button v-if="canWrite" size="small" text @click="selectUniversalOnly">只选通用模块</el-button>
        <el-button v-if="canWrite" size="small" text @click="selectedModules = []">清空选择</el-button>
        <span class="spacer"></span>
        <span class="hint">
          已选 <b>{{ selectedModules.length }}</b> 个模块 · 下方列出 <b>{{ selectedClauses.length }}</b> 条条款
        </span>
      </div>

      <div v-if="!selectedClauses.length" class="hint" style="padding: 18px 0; text-align: center">
        还没有选择模块——点上面的模块按钮，相关条款会自动出现在这里。
      </div>

      <el-table v-else :data="selectedClauses" size="small" max-height="520">
        <el-table-column v-if="app.showCodes" prop="id" label="条款" width="120" />
        <el-table-column prop="module" label="模块" width="130" show-overflow-tooltip />
        <el-table-column prop="title" label="内容" min-width="260" show-overflow-tooltip />
        <el-table-column label="级别" width="76">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === '强制' ? 'danger' : 'info'" effect="plain">{{ row.level }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="裁剪结论" width="140">
          <template #default="{ row }">
            <el-select v-model="row.tailor" size="small" placeholder="待定" :disabled="!canWrite" @change="onTailorChange(row)">
              <el-option label="适用" value="适用" />
              <el-option label="不适用" value="不适用" />
              <el-option label="替代" value="替代" />
              <el-option label="豁免" value="豁免" />
            </el-select>
          </template>
        </el-table-column>
        <el-table-column label="理由 / 审批" min-width="220">
          <template #default="{ row }">
            <el-input
              v-model="row.reason" size="small"
              :disabled="!canWrite || !['不适用', '替代', '豁免'].includes(row.tailor)"
              placeholder="不适用必须写理由，并由第二人确认"
            />
          </template>
        </el-table-column>
      </el-table>

      <div class="card-h" style="margin-top: 14px">
        <b style="font-size: 13px">补充条款（本项目特有）</b>
        <span class="sub">客户合同、行业要求里标准没写的，加在这里</span>
        <span class="right">
          <el-button v-if="canWrite" size="small" @click="addDlg = true">添加条款</el-button>
        </span>
      </div>
      <div v-if="!extras.length" class="hint">还没有补充条款。</div>
      <el-table v-else :data="extras" size="small">
        <el-table-column prop="id" label="编号" width="130" />
        <el-table-column prop="title" label="内容" min-width="260" show-overflow-tooltip />
        <el-table-column prop="module" label="模块" width="130" />
        <el-table-column label="级别" width="76">
          <template #default="{ row }">
            <el-tag size="small" :type="row.level === '强制' ? 'danger' : 'info'" effect="plain">{{ row.level }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="操作" width="90" v-if="canWrite">
          <template #default="{ row }">
            <el-button size="small" text type="danger" @click="removeExtra(row)">删除</el-button>
          </template>
        </el-table-column>
      </el-table>

      <el-dialog v-model="addDlg" title="添加补充条款" width="520px">
        <el-form label-width="92px" size="default">
          <el-form-item label="编号"><el-input v-model="extraForm.id" placeholder="如 CUST-003 / 内部-安全-01" /></el-form-item>
          <el-form-item label="内容"><el-input v-model="extraForm.title" type="textarea" :rows="2" placeholder="一句话说清要求" /></el-form-item>
          <el-form-item label="所属模块">
            <el-select v-model="extraForm.module" style="width: 100%" filterable allow-create>
              <el-option v-for="m in moduleNames" :key="m" :label="m" :value="m" />
            </el-select>
          </el-form-item>
          <el-form-item label="级别">
            <el-radio-group v-model="extraForm.level">
              <el-radio-button value="强制">强制</el-radio-button>
              <el-radio-button value="建议">建议</el-radio-button>
            </el-radio-group>
          </el-form-item>
        </el-form>
        <template #footer>
          <el-button size="small" @click="addDlg = false">取消</el-button>
          <el-button type="primary" size="small" @click="addExtra">添加</el-button>
        </template>
      </el-dialog>

      <el-dialog
        v-model="importDlg"
        title="导入条款（CSV）"
        width="780px"
        :close-on-click-modal="false"
        @closed="resetImport"
      >
        <div class="row" style="gap: 10px; flex-wrap: wrap; margin-bottom: 10px">
          <el-button size="small" @click="downloadTemplate">下载模板</el-button>
          <input ref="fileInputRef" class="imp-file" type="file" accept=".csv" @change="onFileChange" />
          <span class="hint">表头：条款号,模块,内容,级别；仅 .csv，文件不超过 2MB</span>
        </div>
        <div v-if="importFileName" class="hint" style="margin-bottom: 8px">
          已读取：<b>{{ importFileName }}</b>
          <template v-if="importRows.length">（{{ importRows.length }} 行，预览前 {{ importPreview.length }} 行）</template>
        </div>

        <el-alert v-if="importError" :title="importError" type="error" :closable="false" show-icon style="margin-bottom: 10px" />

        <template v-if="importRows.length">
          <div class="row" style="margin-bottom: 8px; flex-wrap: wrap">
            <el-tag size="small" effect="plain">共 {{ importRows.length }} 行</el-tag>
            <el-tag size="small" type="success" effect="plain">可导入 {{ importValidCount }} 条</el-tag>
            <el-tag v-if="importBadCount" size="small" type="danger" effect="plain">跳过 {{ importBadCount }} 条</el-tag>
            <span class="spacer"></span>
            <span class="hint">红底行不会导入；模块留空自动归入「导入未分组」</span>
          </div>
          <el-table :data="importPreview" size="small" max-height="320" :row-class-name="importRowClass">
            <el-table-column label="行" width="52">
              <template #default="{ row }"><span class="muted">{{ row.rowNo }}</span></template>
            </el-table-column>
            <el-table-column prop="id" label="条款号" width="128" show-overflow-tooltip />
            <el-table-column label="模块" width="140" show-overflow-tooltip>
              <template #default="{ row }">
                <span>{{ row.module }}</span>
                <el-tag v-if="row.moduleFilled" size="small" type="info" effect="plain" style="margin-left: 6px">自动</el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="title" label="内容" min-width="220" show-overflow-tooltip />
            <el-table-column label="级别" width="76">
              <template #default="{ row }">
                <el-tag size="small" :type="row.level === '强制' ? 'danger' : 'info'" effect="plain">{{ row.level }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column label="校验" min-width="170">
              <template #default="{ row }">
                <span v-if="!row.errors.length" class="imp-ok">可导入</span>
                <span v-else class="imp-bad-text">{{ row.errors.join('；') }}</span>
              </template>
            </el-table-column>
          </el-table>
        </template>
        <div v-else-if="!importError" class="hint" style="padding: 10px 0">
          还没有选择文件。先「下载模板」按表头填好（UTF-8 编码），再选择 CSV 预览校验结果。
        </div>

        <template #footer>
          <span class="hint" style="float: left; line-height: 28px">
            导入后进入「补充条款」，可在上方逐条改裁剪结论
          </span>
          <el-button size="small" @click="importDlg = false">取消</el-button>
          <el-button type="primary" size="small" :disabled="!importValidCount" @click="confirmImport">
            确认导入 {{ importValidCount }} 条
          </el-button>
        </template>
      </el-dialog>

      <div class="hint" style="margin-top: 8px">
        单人模式：「不适用」升级为延迟复核（24h 后生效），报告首页会标注「未经第二人确认」。
      </div>
    </div>

    <div class="grid g2" style="margin-top: 12px">
      <div class="card">
        <div class="card-h"><b>角色视图</b><span class="sub">同一份绑定，三套投影</span></div>
        <el-table :data="views" size="small">
          <el-table-column prop="cat" label="条款类别" min-width="150" />
          <el-table-column label="开发" width="70" align="center"><template #default="{ row }">{{ row.dev }}</template></el-table-column>
          <el-table-column label="白盒" width="70" align="center"><template #default="{ row }">{{ row.wb }}</template></el-table-column>
          <el-table-column label="黑盒" width="90" align="center">
            <template #default="{ row }">
              <el-tag size="small" :type="row.bb === '禁' ? 'danger' : row.bb === '判据' ? 'warning' : 'success'" effect="plain">{{ row.bb }}</el-tag>
            </template>
          </el-table-column>
        </el-table>
        <div class="hint" style="margin-top: 8px">黑盒只给「可观察判据」，不给实现——否则盲测独立性失效。</div>
      </div>

      <div class="card">
        <div class="card-h"><b>读取接口</b><span class="sub">AI 不读标准原文，读能力矩阵视图</span></div>
        <pre class="mono" style="background: #f8fafc; border: 1px solid var(--ah-border); border-radius: 8px; padding: 10px; margin: 0; overflow: auto">GET /api/projects/ENG/standards?role=bb&amp;expand=0
CLI accepthub standards pull --project ENG --role dev

→ clause_id / 级别 / 适用结论 / 判定方式
  证据要求 / 关联能力 / 摘要 / 版本哈希</pre>
        <div class="hint" style="margin-top: 8px">
          提交证据时要回填条款版本哈希，与绑定不一致 → 拒收（防「按旧版标准交付」）。
        </div>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, reactive, ref, watch } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { app, canWrite, isClient, logAudit, notify } from '@/stores/app'
import { clauses as rawClauses, packs } from '@/data/mock'
import { toCsv, parseCsv, downloadText } from '@/utils/csv'

const frozen = ref(true)
const packRows = ref(packs.map((p) => ({ ...p })))
// 通用模块：几乎每个项目都会涉及，一键套用
const UNIVERSAL_MODULES = ['功能与UI', '安全与权限', '数据与迁移', '运维与备份', '交互与流程', '性能与容量', '安全、隐私与审计', '测试、验收与门禁']

const clauses = ref(rawClauses.map((c) => ({ ...c, tailor: '适用', reason: '' })))
const extras = ref([])
const addDlg = ref(false)
const extraForm = reactive({ id: '', title: '', module: '客户补充', level: '强制' })
const allClauses = computed(() => [...clauses.value, ...extras.value])
const tailored = computed(() => allClauses.value.filter((c) => c.tailor === '适用').length)
const exempted = computed(() => allClauses.value.filter((c) => ['不适用', '替代', '豁免'].includes(c.tailor)).length)
const pending = computed(() => allClauses.value.filter((c) => !c.tailor).length)

const moduleNames = computed(() => [...new Set(allClauses.value.map((c) => c.module || '未分组'))])

const groups = computed(() => {
  const m = new Map()
  for (const c of allClauses.value) {
    const k = c.module || '未分组'
    if (!m.has(k)) m.set(k, [])
    m.get(k).push(c)
  }
  return [...m.entries()].map(([module, items]) => ({
    module,
    items,
    universal: UNIVERSAL_MODULES.includes(module),
    applicable: items.filter((c) => c.tailor === '适用').length,
  }))
})

// 选中的模块（默认：全部选中，进来就能看到全部条款）
const selectedModules = ref(groups.value.map((g) => g.module))

const selectedClauses = computed(() =>
  allClauses.value.filter((c) => selectedModules.value.includes(c.module || '未分组')),
)

function toggleModule(module) {
  const i = selectedModules.value.indexOf(module)
  if (i >= 0) selectedModules.value.splice(i, 1)
  else selectedModules.value.push(module)
}

function selectAllModules() {
  selectedModules.value = groups.value.map((g) => g.module)
  ElMessage.success('已选中全部模块')
}

function selectUniversalOnly() {
  selectedModules.value = groups.value.filter((g) => g.universal).map((g) => g.module)
  ElMessage.success('只选了通用模块')
}

function onTailorChange(row) {
  if (['不适用', '替代', '豁免'].includes(row.tailor) && !row.reason) {
    row.reason = ''
  }
}

const universalClauseCount = computed(
  () => allClauses.value.filter((c) => UNIVERSAL_MODULES.includes(c.module)).length,
)

function setModule(module, verdict) {
  allClauses.value.filter((c) => (c.module || '未分组') === module).forEach((c) => {
    c.tailor = verdict
    if (verdict === '不适用' && !c.reason) c.reason = `本项目不涉及${module}相关能力`
  })
  ElMessage.success(`「${module}」已全部设为${verdict}`)
}

function applyUniversal() {
  let n = 0
  allClauses.value.forEach((c) => {
    if (UNIVERSAL_MODULES.includes(c.module) && c.tailor !== '适用') {
      c.tailor = '适用'
      n++
    }
  })
  logAudit('一键套用通用模块', '裁剪', `${n} 条转为「适用」`)
  ElMessage.success(n ? `已套用通用模块：${n} 条转为「适用」` : '通用模块已是「适用」')
}

function resetAll() {
  allClauses.value.forEach((c) => { c.tailor = ''; c.reason = '' })
  ElMessage.info('已全部重置为待定')
}

function addExtra() {
  if (!extraForm.id.trim() || !extraForm.title.trim()) {
    ElMessage.warning('编号与内容都要填')
    return
  }
  if (allClauses.value.some((c) => c.id === extraForm.id.trim())) {
    ElMessage.warning('编号已存在')
    return
  }
  extras.value.push({
    id: extraForm.id.trim(), title: extraForm.title.trim(), module: extraForm.module,
    level: extraForm.level, method: '人工', evidence: '本条要求对应的证据', caps: [],
    tailor: '适用', reason: '', extra: true,
  })
  logAudit('添加补充条款', extraForm.id.trim(), extraForm.title.trim())
  addDlg.value = false
  extraForm.id = ''; extraForm.title = ''
  ElMessage.success('已添加')
}

function removeExtra(row) {
  const i = extras.value.findIndex((x) => x.id === row.id)
  if (i >= 0) {
    extras.value.splice(i, 1)
    ElMessage.success('已删除')
  }
}

// ---------------- CSV 导出：当前裁剪结果 ----------------
const CSV_COLUMNS = [
  { key: 'id', label: '条款号' },
  { key: 'module', label: '模块' },
  { key: 'title', label: '内容' },
  { key: 'level', label: '级别' },
  { key: 'tailor', label: '裁剪结论' },
  { key: 'reason', label: '理由' },
]

function fileStamp() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}${p(d.getMonth() + 1)}${p(d.getDate())}-${p(d.getHours())}${p(d.getMinutes())}`
}

function exportTailor() {
  const rows = allClauses.value
  if (!rows.length) {
    ElMessage.warning('当前没有可导出的条款')
    return
  }
  const name = `裁剪结果_${fileStamp()}.csv`
  try {
    const text = toCsv(
      rows.map((c) => ({
        id: c.id,
        module: c.module || '未分组',
        title: c.title,
        level: c.level || '',
        tailor: c.tailor || '待定',
        reason: c.reason || '',
      })),
      CSV_COLUMNS,
    )
    downloadText(text, name)
    logAudit('导出裁剪结果', '裁剪', `${rows.length} 条`)
    notify('裁剪结果已导出', 'success', `${name} · ${rows.length} 条（含补充条款）`)
    ElMessage.success(`已导出 ${rows.length} 条裁剪结果`)
  } catch (e) {
    ElMessage.error('导出失败：' + (e?.message || '未知错误'))
  }
}

// ---------------- CSV 导入：批量补充条款 ----------------
const MAX_CSV_BYTES = 2 * 1024 * 1024
const importDlg = ref(false)
const importFileName = ref('')
const importRows = ref([])
const importError = ref('')
const fileInputRef = ref(null)

const importPreview = computed(() => importRows.value.slice(0, 10))
const importValidRows = computed(() => importRows.value.filter((r) => !r.errors.length))
const importValidCount = computed(() => importValidRows.value.length)
const importBadCount = computed(() => importRows.value.length - importValidCount.value)
const importRowClass = ({ row }) => (row.errors.length ? 'imp-bad-row' : '')

function normalizeLevel(raw) {
  const s = String(raw ?? '').trim()
  if (!s) return '强制'
  if (/建议|推荐/.test(s)) return '建议'
  return '强制'
}

function openImport() {
  if (!canWrite.value) {
    ElMessage.warning('甲方只读：允许导出，不允许导入条款')
    return
  }
  resetImport()
  importDlg.value = true
}

function resetImport() {
  importRows.value = []
  importError.value = ''
  importFileName.value = ''
  if (fileInputRef.value) fileInputRef.value.value = ''
}

function downloadTemplate() {
  const rows = [
    { id: 'CUST-101', module: '客户安全要求', title: '示例：后台接口须记录操作人、时间与来源 IP', level: '强制' },
    { id: 'CUST-102', module: '交付与验收', title: '示例：上线前提供回滚演练记录（含耗时）', level: '强制' },
    { id: 'CUST-103', module: '', title: '示例：模块留空时自动归入「导入未分组」', level: '建议' },
  ]
  downloadText(
    toCsv(rows, [
      { key: 'id', label: '条款号' },
      { key: 'module', label: '模块' },
      { key: 'title', label: '内容' },
      { key: 'level', label: '级别' },
    ]),
    '条款导入模板.csv',
  )
  ElMessage.success('模板已下载：按表头填写，保存为 UTF-8 CSV 后再导入')
}

async function onFileChange(e) {
  const file = e.target.files && e.target.files[0]
  if (!file) return

  importRows.value = []
  importError.value = ''
  importFileName.value = file.name || ''

  const reject = (msg) => {
    importError.value = msg
    ElMessage.error(msg)
    if (e.target) e.target.value = ''
  }

  if (!/\.csv$/i.test(file.name || '')) {
    reject('只支持 .csv 文件')
    return
  }
  if (file.size > MAX_CSV_BYTES) {
    reject(`文件过大（${(file.size / 1024 / 1024).toFixed(1)}MB），上限 2MB；请拆分成多个文件`)
    return
  }
  if (!file.size) {
    reject('文件是空的')
    return
  }

  let text = ''
  try {
    text = await file.text()
  } catch {
    reject('读取文件失败，请重新选择')
    return
  }
  if (e.target) e.target.value = '' // 允许再次选择同一个文件

  if (text.includes('\ufffd')) {
    reject('文件编码不是 UTF-8（Excel 请另存为「CSV UTF-8」后再导入）')
    return
  }

  const parsed = parseCsv(text)
  if (!parsed.length) {
    reject('没有解析到数据行（只有表头或内容为空）')
    return
  }
  const headers = Object.keys(parsed[0])
  const missing = ['条款号', '内容'].filter((h) => !headers.includes(h))
  if (missing.length) {
    reject(`表头缺少「${missing.join('」「')}」，应为：条款号,模块,内容,级别`)
    return
  }

  const existing = new Set(allClauses.value.map((c) => String(c.id).trim()))
  const seen = new Set()
  importRows.value = parsed.map((r, i) => {
    const id = String(r['条款号'] ?? '').trim()
    const title = String(r['内容'] ?? '').trim()
    const moduleRaw = String(r['模块'] ?? '').trim()
    const errors = []
    if (!id) errors.push('条款号为空')
    if (!title) errors.push('内容为空')
    if (id && existing.has(id)) errors.push('条款号与现有条款重复')
    else if (id && seen.has(id)) errors.push('条款号在文件内重复')
    if (id) seen.add(id)
    return {
      rowNo: i + 2,
      id,
      title,
      module: moduleRaw || '导入未分组',
      moduleFilled: !moduleRaw,
      level: normalizeLevel(r['级别']),
      errors,
    }
  })
  if (importValidCount.value) {
    if (importBadCount.value) {
      ElMessage.warning(`解析完成：可导入 ${importValidCount.value} 条，${importBadCount.value} 条标红待修正`)
    } else {
      ElMessage.success(`解析完成：${importValidCount.value} 条全部可导入`)
    }
  } else {
    ElMessage.warning('解析完成，但没有可导入的行，请按提示修正后重选文件')
  }
}

function confirmImport() {
  const valid = importValidRows.value
  if (!valid.length) {
    ElMessage.warning('没有可导入的行')
    return
  }
  valid.forEach((r) => {
    // 导入后自动选中所属模块，下方清单立即可见（沿用「勾选模块→自动展示」的交互）
    if (!selectedModules.value.includes(r.module)) selectedModules.value.push(r.module)
    extras.value.push({
      id: r.id,
      title: r.title,
      module: r.module,
      level: r.level,
      method: '人工',
      tailor: '适用',
      reason: '',
      extra: true,
    })
  })
  const skipped = importRows.value.length - valid.length
  logAudit('导入条款', 'CSV', `成功 ${valid.length} 条 / 跳过 ${skipped} 条`)
  notify('条款已导入', 'success', `成功 ${valid.length} 条 / 跳过 ${skipped} 条 · 已并入补充条款`)
  ElMessage.success(`已导入 ${valid.length} 条${skipped ? `，跳过 ${skipped} 条` : ''}`)
  importDlg.value = false
  resetImport()
}

const page = ref(1)
const pageSize = ref(20)

const total = computed(() => clauses.value.length)
const pageCount = computed(() => Math.max(1, Math.ceil(total.value / pageSize.value)))
const pagedClauses = computed(() =>
  clauses.value.slice((page.value - 1) * pageSize.value, page.value * pageSize.value),
)

watch([pageSize], () => {
  page.value = 1
})

const views = [
  { cat: '需求与验收标准', dev: '读', wb: '读', bb: '读' },
  { cat: 'UI 与交互', dev: '读', wb: '读', bb: '读' },
  { cat: '接口与契约', dev: '读', wb: '读', bb: '判据' },
  { cat: '架构与实现', dev: '读', wb: '读', bb: '禁' },
  { cat: '数据与迁移', dev: '读', wb: '读', bb: '禁' },
  { cat: '性能与安全', dev: '读', wb: '读', bb: '判据' },
  { cat: '运维与交付', dev: '读', wb: '读', bb: '读' },
]

async function toggleFreeze() {
  if (!canWrite.value) return

  if (frozen.value) {
    // 解冻：必须填写变更单号 + 理由，取消静默返回
    let changeNo = ''
    let reason = ''
    try {
      const noRes = await ElMessageBox.prompt(
        '解冻会让项目标准绑定失效，AI 与证据将不再锚定同一份哈希。请先填写变更单号。',
        '解冻（需变更单）',
        {
          confirmButtonText: '下一步',
          cancelButtonText: '取消',
          inputPlaceholder: 'CHG-20261208-01',
          inputValidator: (v) => {
            const val = String(v || '').trim().toUpperCase()
            return /^CHG-\d{4,12}-\d{2}$/.test(val)
              ? true
              : '格式应为 CHG-2026xxxx-01（示例 CHG-20261208-01）'
          },
        },
      )
      changeNo = String(noRes.value).trim().toUpperCase()

      const reasonRes = await ElMessageBox.prompt(
        `变更单 ${changeNo}：请填写解冻理由（至少 6 个字）。`,
        '解冻理由',
        {
          confirmButtonText: '确认解冻',
          cancelButtonText: '取消',
          inputType: 'textarea',
          inputPlaceholder: '范围外变更 / 客户要求调整标准包（需附依据）',
          inputValidator: (v) => (String(v || '').trim().length >= 6 ? true : '解冻理由至少 6 个字'),
        },
      )
      reason = String(reasonRes.value).trim()
    } catch {
      return // 取消：静默返回，绑定保持冻结
    }

    frozen.value = false
    logAudit('解冻绑定', changeNo, reason)
    notify('项目绑定已解冻（演示）', 'warning', `变更单 ${changeNo}：${reason}`)
    ElMessage.success('绑定已解冻（演示）')
    return
  }

  // 冻结：二次确认
  try {
    await ElMessageBox.confirm(
      '冻结会生成新的绑定哈希；未回填该哈希的既有证据将被视为「按旧版标准提交」而拒收。',
      '冻结绑定',
      { confirmButtonText: '确认冻结', cancelButtonText: '取消', type: 'warning' },
    )
  } catch {
    return
  }
  frozen.value = true
  logAudit('冻结绑定', '项目标准绑定', '重新冻结并更新绑定哈希（演示）')
  notify('项目绑定已冻结（演示）', 'success', '绑定哈希已更新，证据需回填新哈希')
  ElMessage.success('绑定已冻结（演示）')
}

async function unbind(row) {
  if (!canWrite.value) return
  try {
    await ElMessageBox.confirm(
      `解绑标准包「${row.name}」会改变适用条款与证据判据，确认解绑？`,
      '解绑标准包',
      { confirmButtonText: '解绑', cancelButtonText: '取消', type: 'warning' },
    )
  } catch {
    return // 取消：静默返回
  }
  packRows.value = packRows.value.filter((p) => p.id !== row.id)
  clauses.value = clauses.value.filter((c) => c.pack !== row.id)
  page.value = 1
  logAudit('解绑标准包', row.id, row.name)
  notify('标准包已解绑（演示）', 'warning', `${row.name} ${row.version}`)
  ElMessage.success('已解绑（演示）')
}
</script>

<style scoped>
.chip-bar { display: flex; flex-wrap: wrap; gap: 8px; margin-top: 4px; }
.chip {
  display: inline-flex; align-items: center; gap: 5px;
  padding: 5px 10px; border-radius: 999px; cursor: pointer; font-size: 12.5px;
  border: 1px solid var(--ah-border); background: #fff; color: #4b5563;
  transition: all .15s;
}
.chip:hover { border-color: #93c5fd; color: #2563eb; }
.chip.on { background: #eef4ff; border-color: #93c5fd; color: #1d4ed8; font-weight: 600; }
.chip b { font-weight: 600; color: #6b7280; }
.chip em {
  font-style: normal; font-size: 10.5px; padding: 0 5px; border-radius: 999px;
  background: #dcfce7; color: #15803d;
}
.chip-ok { color: #16a34a; font-weight: 700; }

/* CSV 导入：原生文件选择 + 校验标红 */
.imp-file { font-size: 12px; color: #4b5563; max-width: 240px; }
.imp-ok { color: #16a34a; font-size: 12px; }
.imp-bad-text { color: #b91c1c; font-size: 12px; }
:deep(.imp-bad-row > td.el-table__cell) { background: #fef2f2 !important; }

.pager {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 12px;
  flex-wrap: wrap;
  margin-top: 12px;
}
</style>
