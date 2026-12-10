<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>标准包</b>
        <span class="sub">标准包 = 条款 + 检查器 + 交付物清单 + 版本哈希</span>
        <span class="right"><el-button type="primary" size="small" @click="importDlg = true"><el-icon><Upload /></el-icon>导入标准包</el-button></span>
      </div>
      <el-table :data="packs" size="small">
        <el-table-column prop="id" label="包ID" width="150" />
        <el-table-column prop="name" label="名称" min-width="200" />
        <el-table-column prop="version" label="版本" width="80" />
        <el-table-column label="类型" width="140">
          <template #default="{ row }">
            <el-tag size="small" :type="row.kind === 'standard' ? '' : 'success'" effect="plain">
              {{ row.kind === 'standard' ? '规范条款' : '行业矩阵' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="clauses" label="条款" width="70" align="right" />
        <el-table-column prop="hard" label="硬性" width="70" align="right" />
        <el-table-column label="SHA256" min-width="170">
          <template #default="{ row }"><span class="mono">{{ row.sha }}</span></template>
        </el-table-column>
        <el-table-column prop="date" label="生效日" width="110" />
        <el-table-column label="状态" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.status === '生效' ? 'success' : 'warning'" effect="plain">{{ row.status }}</el-tag>
          </template>
        </el-table-column>
      </el-table>
      <div class="hint" style="margin-top: 10px">
        规则：<b>条款没有判定方式就不许入库</b>（自动 / 任务 / 人工 / 不适用 四选一），这是「标准空转」的解药。
        多包并存时冲突必须显式裁决，不允许静默取其一。
      </div>
    </div>

    <div class="card">
      <el-tabs v-model="tab">
        <el-tab-pane :label="`标准全文（${std.stats.total} 条）`" name="full">
          <el-alert
            type="info" :closable="false" show-icon style="margin-bottom: 10px"
            :title="`来自 docs/企业级开发标准_V1.0.0.md 全文解析：共 ${std.stats.total} 条，其中强制 ${std.stats.strong} 条、可自动判定 ${std.stats.auto} 条。点任意一行读原文。`"
          />
          <div class="row" style="margin-bottom: 10px; flex-wrap: wrap">
            <el-input v-model="stdKw" placeholder="搜条款号 / 标题 / 正文关键词" size="small" clearable style="width: 300px" />
            <el-select v-model="stdModule" placeholder="功能模块" size="small" clearable filterable style="width: 220px">
              <el-option v-for="m in stdModules" :key="m.name" :label="`${m.name}（${m.count}）`" :value="m.name" />
            </el-select>
            <el-select v-model="stdDomain" placeholder="附录域" size="small" clearable style="width: 120px">
              <el-option v-for="d in stdDomains" :key="d" :label="d" :value="d" />
            </el-select>
            <el-select v-model="stdLevel" placeholder="级别" size="small" clearable style="width: 110px">
              <el-option v-for="l in ['强制', '建议', '参考']" :key="l" :label="l" :value="l" />
            </el-select>
            <el-select v-model="stdMethod" placeholder="判定方式" size="small" clearable style="width: 120px">
              <el-option v-for="m in ['自动', '任务', '人工']" :key="m" :label="m" :value="m" />
            </el-select>
            <span class="spacer"></span>
            <span class="hint">命中 {{ stdFiltered.length }} 条</span>
          </div>
          <el-table :data="stdPaged" size="small" @row-click="openStd" style="cursor: pointer" max-height="560">
            <el-table-column prop="id" label="条款号" width="100" />
            <el-table-column prop="title" label="条款" min-width="280" show-overflow-tooltip />
            <el-table-column prop="module" label="模块" width="200" show-overflow-tooltip />
            <el-table-column prop="path" label="章节路径" min-width="200" show-overflow-tooltip />
            <el-table-column label="级别" width="80">
              <template #default="{ row }">
                <el-tag size="small" :type="row.level === '强制' ? 'danger' : row.level === '建议' ? 'warning' : 'info'" effect="plain">
                  {{ row.level }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="method" label="判定" width="70" />
          </el-table>
          <div class="pager">
            <span class="hint">第 {{ stdPage }} / {{ stdPageCount }} 页 · 共 {{ stdFiltered.length }} 条</span>
            <el-pagination v-model:current-page="stdPage" :page-size="stdSize" :total="stdFiltered.length"
              layout="prev, pager, next" background small />
          </div>
        </el-tab-pane>

        <el-tab-pane label="精选条款（含判定与证据）" name="clause">
          <div class="row" style="margin-bottom: 10px">
            <el-input v-model="kw" placeholder="搜索条款号 / 标题" size="small" clearable style="width: 260px" />
            <el-select v-model="pk" placeholder="所属包" size="small" clearable style="width: 190px">
              <el-option v-for="p in packs" :key="p.id" :label="p.name + ' ' + p.version" :value="p.id" />
            </el-select>
            <span class="spacer"></span>
            <span class="hint">{{ filtered.length }} 条 · <b>点任意一行可读条款正文</b>（含原文摘录、判定方式、证据要求）</span>
          </div>
          <el-table :data="filtered" size="small" @row-click="openClause" style="cursor: pointer">
            <el-table-column prop="id" label="条款号" width="130" />
            <el-table-column prop="title" label="条款" min-width="300" />
            <el-table-column label="级别" width="80">
              <template #default="{ row }">
                <el-tag size="small" :type="row.level === '强制' ? 'danger' : row.level === '禁止' ? 'danger' : 'info'" effect="plain">
                  {{ row.level }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="method" label="判定方式" width="90" />
            <el-table-column prop="evidence" label="证据要求" min-width="200" />
            <el-table-column label="关联能力" min-width="160">
              <template #default="{ row }">
                <el-tag v-for="c in row.caps" :key="c" size="small" effect="plain" style="margin-right: 4px">{{ c }}</el-tag>
                <span v-if="!row.caps.length" class="muted">未映射</span>
              </template>
            </el-table-column>
          </el-table>
        </el-tab-pane>

        <el-tab-pane label="冲突与升版" name="conflict">
          <el-alert type="warning" :closable="false" show-icon title="检测到 1 处条款冲突，未裁决前相关条款状态为「阻断」" />
          <el-table :data="conflicts" size="small" style="margin-top: 10px">
            <el-table-column prop="topic" label="主题" width="150" />
            <el-table-column prop="a" label="企业包要求" min-width="220" />
            <el-table-column prop="b" label="客户包要求" min-width="220" />
            <el-table-column label="处理" width="200">
              <template #default="{ row }">
                <el-select v-model="row.resolve" size="small" placeholder="选择采用">
                  <el-option label="采用企业包（更严）" value="corp" />
                  <el-option label="采用客户包" value="cust" />
                </el-select>
              </template>
            </el-table-column>
          </el-table>
          <div class="hint" style="margin-top: 10px">
            标准升版必须做 diff：新增/修改/删除条款 → 受影响的证据与签字清单 → 需重评。已签字的项目不改历史结论，标记「按旧版验收」。
          </div>
        </el-tab-pane>

        <el-tab-pane label="交付物清单" name="deliver">
          <el-table :data="deliverTemplate" size="small">
            <el-table-column prop="stage" label="阶段" width="100" />
            <el-table-column prop="items" label="默认交付物" min-width="420" />
            <el-table-column prop="need" label="必需性" width="100" />
          </el-table>
        </el-tab-pane>
      </el-tabs>
    </div>


    <el-drawer v-model="clauseDrawer" :title="cur ? cur.id + ' · ' + cur.title : ''" size="720px">
      <template v-if="cur">
        <el-descriptions :column="2" border size="small">
          <el-descriptions-item label="条款号">{{ cur.id }}</el-descriptions-item>
          <el-descriptions-item label="级别">
            <el-tag size="small" :type="cur.level === '强制' || cur.level === '禁止' ? 'danger' : 'info'" effect="plain">{{ cur.level }}</el-tag>
          </el-descriptions-item>
          <el-descriptions-item label="判定方式">{{ cur.method }}</el-descriptions-item>
          <el-descriptions-item label="所属包">{{ packName(cur.pack) }}</el-descriptions-item>
          <el-descriptions-item label="来源位置" :span="2">{{ cur.origin || '—' }}</el-descriptions-item>
          <el-descriptions-item label="证据要求" :span="2">{{ cur.evidence }}</el-descriptions-item>
          <el-descriptions-item label="关联能力" :span="2">
            <el-tag v-for="c in cur.caps" :key="c" size="small" effect="plain" style="margin-right: 6px">{{ c }}</el-tag>
            <span v-if="!cur.caps.length" class="muted">未映射</span>
          </el-descriptions-item>
        </el-descriptions>

        <div class="sec-title">条款正文</div>
        <div class="clause-body">{{ cur.body || '（这条还没有正文——说明标准包尚未导入全文，需要补录）' }}</div>

        <div class="hint" style="margin-top: 12px">
          正文只读：标准包导入时冻结，修改必须走标准升版（V1.x），不得原地改历史结论。
        </div>
      </template>
    </el-drawer>

    <el-dialog v-model="importDlg" title="导入标准包" width="560px">
      <el-form label-width="90px" size="default">
        <el-form-item label="包文件">
          <el-upload drag style="width: 100%" :auto-upload="false">
            <el-icon class="el-icon--upload"><UploadFilled /></el-icon>
            <div class="el-upload__text">拖入 zip / 目录（manifest + clauses + checks + deliverables）</div>
          </el-upload>
        </el-form-item>
      </el-form>
      <el-alert type="info" :closable="false" show-icon title="入库前校验：条款必须带判定方式与证据要求，否则整包拒绝。" />
      <template #footer>
        <el-button size="small" @click="importDlg = false">取消</el-button>
        <el-button type="primary" size="small" @click="importDlg = false">校验并导入</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup>
import { computed, reactive, ref, watch } from 'vue'
import { clauses, packs } from '@/data/mock'
import stdJson from '@/data/clauses.generated.json'

const tab = ref('clause')
const std = stdJson
const stdKw = ref('')
const stdLevel = ref('')
const stdModule = ref('')
const stdDomain = ref('')
const stdMethod = ref('')
const stdPage = ref(1)
const stdSize = 20
const clauseDrawer = ref(false)
const cur = ref(null)

const stdModules = computed(() => {
  const m = new Map()
  for (const c of stdJson.clauses) {
    const k = c.module || '未分章'
    m.set(k, (m.get(k) || 0) + 1)
  }
  return [...m.entries()]
    .map(([name, count]) => ({ name, count }))
    .sort((a, b) => b.count - a.count)
})
const stdDomains = computed(() => [...new Set(stdJson.clauses.map((c) => c.domain).filter(Boolean))].sort())

const stdFiltered = computed(() => {
  const kw = stdKw.value.trim()
  return stdJson.clauses.filter((c) => {
    if (stdModule.value && (c.module || '未分章') !== stdModule.value) return false
    if (stdDomain.value && c.domain !== stdDomain.value) return false
    if (stdLevel.value && c.level !== stdLevel.value) return false
    if (stdMethod.value && c.method !== stdMethod.value) return false
    if (kw && !(c.id + c.title + c.path + c.body).includes(kw)) return false
    return true
  })
})
const stdPageCount = computed(() => Math.max(1, Math.ceil(stdFiltered.value.length / stdSize)))
const stdPaged = computed(() => {
  const p = Math.min(stdPage.value, stdPageCount.value)
  return stdFiltered.value.slice((p - 1) * stdSize, p * stdSize)
})
watch([stdKw, stdLevel, stdMethod, stdModule, stdDomain], () => { stdPage.value = 1 })

function openStd(row) {
  cur.value = {
    id: row.id,
    title: row.title,
    level: row.level,
    method: row.method,
    pack: 'PACK-CORP-1.0.0',
    origin: `标准 V1.0.0 · ${row.path || '—'} · 原文第 ${row.line} 行`,
    evidence: row.method === '自动' ? '按条款要求留可复核证据（脚本输出/响应/日志）' : '按条款要求留可复核证据',
    caps: [],
    body: row.body,
  }
  clauseDrawer.value = true
}

function openClause(row) {
  cur.value = row
  clauseDrawer.value = true
}

function packName(id) {
  const p = packs.find((x) => x.id === id)
  return p ? p.name + ' ' + p.version : id
}
const kw = ref('')
const pk = ref('')
const importDlg = ref(false)

const filtered = computed(() =>
  clauses.filter((c) => {
    if (kw.value && !(c.id + c.title + (c.body || '')).includes(kw.value)) return false
    if (pk.value && c.pack !== pk.value) return false
    return true
  }),
)

const conflicts = reactive([
  { topic: '离线使用', a: '未要求', b: '必须支持断网使用', resolve: '' },
])

const deliverTemplate = [
  { stage: '启动', items: '范围说明书 / 验收计划 / 角色权限矩阵 / 范围外清单', need: '必需' },
  { stage: '设计', items: '架构说明 / 接口契约 / UI 状态矩阵 / 数据模型 / 权限矩阵', need: '必需' },
  { stage: '开发', items: '源码包 / 构建脚本 / 依赖清单(SBOM) / 配置说明', need: '必需' },
  { stage: '测试', items: '用例清单 / 测试报告 / 证据包 / 缺陷与缺口清单', need: '必需' },
  { stage: '交付', items: '安装包（五形态）/ 部署手册 / 运维手册 / 回滚预案 / 交接单', need: '必需' },
  { stage: '上线', items: '监控与告警配置 / 备份恢复演练记录 / 观察期计划', need: '按类型' },
  { stage: '签收', items: '签收单 / 签字快照 / SHA256 清单', need: '必需' },
]
</script>
