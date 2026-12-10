<template>
  <div>
    <!-- 顶部：一句话说清这是干什么的、现在在哪一步 -->
    <div class="card" style="background: linear-gradient(135deg, #f7faff 0%, #ffffff 60%)">
      <div class="row" style="align-items: flex-start; gap: 16px; flex-wrap: wrap">
        <div style="flex: 1; min-width: 320px">
          <div style="font-size: 18px; font-weight: 700; margin-bottom: 6px">
            从这一步开始：把一个项目走完一遍验收
          </div>
          <div class="hint" style="font-size: 13px; line-height: 1.9">
            这个系统只做三件事：<b>查漏项</b>（体检）→ <b>看能不能放行</b>（门禁）→ <b>留证据签字</b>（验收）。
            下面八步就是完整流程；每步都标了现在做没做，点按钮直接跳到对应页面。
          </div>
        </div>
        <div class="progress-box">
          <el-progress type="dashboard" :percentage="Math.round((doneCount / steps.length) * 100)" :width="96" color="#2563eb" />
          <div class="hint" style="text-align: center; margin-top: 4px">
            {{ doneCount }} / {{ steps.length }} 步
          </div>
        </div>
      </div>

      <div class="row" style="margin-top: 14px; flex-wrap: wrap">
        <el-tag size="small" effect="plain">项目 {{ projectCount }}</el-tag>
        <el-tag size="small" effect="plain">候选版本 {{ candidateCount }}</el-tag>
        <el-tag size="small" effect="plain" :type="frozenCount ? 'success' : 'info'">已冻结 {{ frozenCount }}</el-tag>
        <el-tag v-if="workspace.fromSeed" size="small" type="warning" effect="plain">
          当前是演示数据
        </el-tag>
        <span class="spacer"></span>
        <el-button size="small" @click="doExport">导出备份</el-button>
        <el-button size="small" :disabled="!canWrite" @click="resetDemo">恢复演示数据</el-button>
        <el-button size="small" type="danger" plain :disabled="!canWrite" @click="clearAllData">清空全部数据</el-button>
      </div>
    </div>

    <!-- 八步主线 -->
    <div class="steps">
      <div
        v-for="(s, i) in steps"
        :key="s.key"
        class="step-card"
        :class="{ done: s.done, current: currentKey === s.key }"
      >
        <div class="step-no">{{ s.done ? '✓' : i + 1 }}</div>
        <div class="step-body">
          <div class="step-title">
            {{ s.title }}
            <el-tag v-if="s.done" size="small" type="success" effect="plain">已完成</el-tag>
            <el-tag v-else-if="currentKey === s.key" size="small" type="primary" effect="plain">现在做这一步</el-tag>
          </div>
          <div class="step-desc">{{ s.desc }}</div>
        </div>
        <div class="step-act">
          <el-button size="small" :type="s.done ? 'default' : 'primary'" @click="$router.push(s.to)">
            {{ s.action }}
          </el-button>
        </div>
      </div>
    </div>

    <!-- 空工作区时的引导 -->
    <div v-if="projectCount === 0" class="card" style="text-align: center; padding: 34px">
      <EmptyState
        icon="FolderAdd"
        title="工作区是空的"
        desc="没有项目就没有体检、没有证据、没有验收。先建一个项目，或者恢复演示数据看看效果。"
      />
      <div class="row" style="justify-content: center; margin-top: 12px">
        <el-button type="primary" size="small" @click="$router.push('/projects')">去建项目</el-button>
        <el-button size="small" :disabled="!canWrite" @click="resetDemo">恢复演示数据</el-button>
      </div>
    </div>

    <!-- 说明：哪些能存、哪些还是演示 -->
    <div class="card">
      <div class="card-h"><b>关于"能不能存住"</b><span class="sub">诚实标注，不糊弄</span></div>
      <el-table :data="storageRows" size="small">
        <el-table-column prop="what" label="数据" width="180" />
        <el-table-column prop="where" label="存在哪" width="220" />
        <el-table-column label="刷新后" width="120">
          <template #default="{ row }">
            <el-tag size="small" :type="row.keep ? 'success' : 'warning'" effect="plain">
              {{ row.keep ? '保留' : '回原样' }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明" min-width="280" />
      </el-table>
      <div class="hint" style="margin-top: 8px">
        后端接入后（C++ 服务 + SQLite），缺口/任务/门禁/签字都会变成"存住"的数据；
        现在只有项目与候选版本是真存的，其余为演示数据——不假装。
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import { canWrite, logAudit, notify } from '@/stores/app'
import { download } from '@/utils/zip'
import {
  candidateCount, clearAll, doneCount, exportJson, frozenCount,
  projectCount, resetToDemo, steps, workspace,
} from '@/stores/workspace'

const router = useRouter()
const currentKey = computed(() => (steps.value.find((s) => !s.done) || {}).key || '')

const storageRows = [
  { what: '项目 / 候选版本', where: '浏览器 localStorage', keep: true, note: '真存；换浏览器/清缓存会丢，后端接入后迁到服务端' },
  { what: '账号', where: '服务端（D1 已接通）', keep: true, note: '账号只存服务端，客户端仅存 token（sessionStorage）' },
  { what: '缺口 / 任务 / 门禁 / 签字', where: '内存（演示数据）', keep: false, note: '刷新回原样；后端接入后落库' },
  { what: '审计与消息', where: '内存（本次会话）', keep: false, note: '后端接入后 append-only 落库' },
]

async function resetDemo() {
  if (!canWrite.value) return ElMessage.warning('甲方只读：不能修改工作区')
  try {
    await ElMessageBox.confirm(
      '将把项目与候选版本恢复为演示数据（EngRise / AcceptanceHub）。当前手工录入的项目会被覆盖。',
      '恢复演示数据',
      { type: 'warning', confirmButtonText: '确认恢复', cancelButtonText: '取消' },
    )
  } catch {
    return
  }
  resetToDemo()
  logAudit('恢复演示数据', '工作区', '项目与候选版本已重置')
  notify('已恢复演示数据', 'info', '项目与候选版本回到初始状态', '/start')
  ElMessage.success('已恢复演示数据')
}

async function clearAllData() {
  if (!canWrite.value) return ElMessage.warning('甲方只读：不能清空工作区')
  try {
    await ElMessageBox.confirm(
      '将清空工作区里的全部项目与候选版本（不可撤销）。建议先「导出备份」。',
      '清空全部数据',
      { type: 'error', confirmButtonText: '确认清空', cancelButtonText: '取消' },
    )
  } catch {
    return
  }
  clearAll()
  logAudit('清空工作区', '全部项目与候选', '用户主动清空')
  notify('工作区已清空', 'warning', '可以重新开始建项目', '/projects')
  ElMessage.success('已清空')
}

function doExport() {
  const blob = new Blob([exportJson()], { type: 'application/json' })
  const name = '工作区备份_' + new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-') + '.json'
  download(blob, name)
  logAudit('导出备份', name, '项目与候选版本')
  notify('工作区备份已导出', 'success', name, '/start')
}
</script>

<style scoped>
.steps { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin: 12px 0; }
@media (max-width: 1200px) { .steps { grid-template-columns: 1fr; } }

.step-card {
  display: flex; align-items: center; gap: 12px;
  background: #fff; border: 1px solid var(--ah-border); border-radius: 10px; padding: 14px 16px;
}
.step-card.current { border-color: #93c5fd; box-shadow: 0 0 0 3px rgba(37, 99, 235, .08); }
.step-card.done { background: #fbfefc; border-color: #bbf7d0; }
.step-no {
  width: 26px; height: 26px; flex: 0 0 26px; border-radius: 50%;
  display: flex; align-items: center; justify-content: center;
  font-size: 12.5px; font-weight: 700;
  background: #eef4ff; color: #2563eb;
}
.step-card.done .step-no { background: #dcfce7; color: #15803d; }
.step-body { flex: 1; min-width: 0; }
.step-title { font-size: 13.5px; font-weight: 600; display: flex; align-items: center; gap: 8px; }
.step-desc { color: #6b7280; font-size: 12px; margin-top: 3px; line-height: 1.6; }
.step-act { flex: 0 0 auto; }
.progress-box { text-align: center; }
</style>
