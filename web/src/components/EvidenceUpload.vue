<template>
  <div class="ev">
    <div
      v-if="!readonly"
      class="ev-drop"
      :class="{ 'is-busy': busy }"
      @click="pick"
      @dragover.prevent
      @drop.prevent="onDrop"
    >
      <el-icon :size="18"><UploadFilled /></el-icon>
      <div class="ev-t">拖入或点击选择证据文件</div>
      <div class="ev-d">
        {{ uploadEnabled
          ? '本地算 SHA256 → 上传服务端复算；以服务端返回的权威 SHA256 为准'
          : '只在本机计算 SHA256，不上传服务器（未绑定 project / target）' }}
      </div>
      <input ref="inputRef" type="file" multiple hidden @change="onPick" />
    </div>

    <div v-if="progress" class="ev-progress">
      <div class="ev-progress-h">
        <span class="ev-progress-t">{{ progress.label }}</span>
        <span class="mono">{{ progress.percent }}%</span>
      </div>
      <el-progress :percentage="progress.percent" :show-text="false" :stroke-width="6" />
    </div>

    <div v-if="failure" class="ev-problems" role="alert">
      <el-icon><WarningFilled /></el-icon>
      <div class="ev-problem-main">
        <div><b>{{ failure.name }}</b>：{{ failure.error }}</div>
        <div v-if="failure.fix" class="ev-fix">修正：{{ failure.fix }}</div>
      </div>
    </div>

    <div v-if="list.length" class="ev-list">
      <div v-for="(e, i) in list" :key="itemKey(e, i)" class="ev-item">
        <el-icon><Document /></el-icon>
        <div class="ev-main">
          <div class="ev-name" :title="nameOf(e)">{{ nameOf(e) }}</div>

          <div v-if="isLegacy(e)" class="ev-meta">
            历史证据 · 无哈希（不冒充已存证）
          </div>
          <template v-else>
            <div class="ev-meta">
              <span>{{ humanSize(e.size) }}</span>
              <span class="ev-sep">·</span>
              <span>{{ e.at || '—' }}</span>
              <template v-if="e.evidence_id">
                <span class="ev-sep">·</span>
                <span class="mono ev-id">{{ e.evidence_id }}</span>
              </template>
            </div>
            <div class="ev-hash">
              <span class="ev-hash-k">{{ hashLabel(e) }}</span>
              <span class="mono ev-sha" :title="e.sha256">{{ e.sha256 }}</span>
            </div>
            <div v-if="isServer(e) && e.local_sha256" class="ev-local">
              本地计算
              <span class="mono">{{ shortSha(e.local_sha256) }}</span>
              <span v-if="e.local_sha256 === e.sha256" class="ev-eq">= 服务端复算一致</span>
              <span v-else class="ev-ne">≠ 服务端复算（以服务端为准）</span>
            </div>
          </template>
        </div>

        <el-tag size="small" :type="sourceType(e)" effect="plain">{{ sourceLabel(e) }}</el-tag>
        <el-button
          v-if="!readonly && isServer(e)"
          size="small" text type="primary"
          :loading="verifying === e.evidence_id"
          @click="verifyOne(e)"
        >
          复算
        </el-button>
        <el-button v-if="!readonly" size="small" text type="danger" @click="removeAt(i)">移除</el-button>
      </div>
    </div>

    <el-empty v-else-if="readonly" description="没有证据" :image-size="50" />

    <div v-if="problems.length" class="ev-problems">
      <el-icon><WarningFilled /></el-icon>
      <div class="ev-problem-main">{{ problems[0] }}</div>
    </div>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue'
import { ElMessage } from 'element-plus'
import { humanSize, sha256File, validateEvidence } from '@/utils/file-hash'
import { uploadEvidence, verifyEvidence } from '@/api/evidence'

const props = defineProps({
  modelValue: { type: Array, default: () => [] },
  readonly: { type: Boolean, default: false },
  maxMB: { type: Number, default: 100 },
  // 缺口 / 工单提交链路：三者齐备（candidate 可空）才上传；否则保持“只算哈希、不上传”的旧行为
  project: { type: String, default: '' },
  candidate: { type: String, default: '' },
  target: { type: String, default: '' },
})
const emit = defineEmits(['update:modelValue', 'uploaded'])

const inputRef = ref()
const busy = ref(false)
const progress = ref(null)
const failure = ref(null)
const verifying = ref('')

const list = computed(() => props.modelValue || [])
const uploadEnabled = computed(() => !props.readonly && !!props.project && !!props.target)
const maxBytes = computed(() => Number(props.maxMB || 100) * 1024 * 1024)
const problems = computed(() =>
  props.readonly ? [] : validateEvidence(list.value, { minBytes: 1 }).problems,
)

function pick() {
  if (busy.value) return
  inputRef.value?.click()
}

function now() {
  const d = new Date()
  const p = (n) => String(n).padStart(2, '0')
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`
}

function itemKey(e, i) {
  if (typeof e === 'string') return 'legacy-' + e + '-' + i
  return (e?.evidence_id || e?.sha256 || e?.name || 'ev') + '-' + i
}

function nameOf(e) {
  return typeof e === 'string' ? e : e?.name || e?.orig_name || '未命名'
}

function isLegacy(e) {
  return typeof e === 'string' || !e || !e.sha256
}

function isServer(e) {
  return !isLegacy(e) && (e.source === 'server' || !!e.evidence_id)
}

function sourceLabel(e) {
  if (isLegacy(e)) return '历史无哈希'
  return isServer(e) ? '服务端' : '仅本地'
}

function sourceType(e) {
  if (isLegacy(e)) return 'warning'
  return isServer(e) ? 'success' : 'info'
}

function hashLabel(e) {
  return isServer(e) ? '权威 SHA256（服务端）' : '本地 SHA256'
}

function shortSha(v) {
  const s = String(v || '')
  return s ? s.slice(0, 16) + '…' : '—'
}

function setProgress(percent, label) {
  progress.value = {
    percent: Math.max(0, Math.min(100, Math.round(percent || 0))),
    label,
  }
}

function rejectEmpty(f) {
  const name = f?.name || '未命名文件'
  failure.value = {
    name,
    error: '空文件不算证据（0 字节）',
    fix: '换一个非空文件；0 字节截图/日志没有证明力',
  }
  ElMessage.warning(`「${name}」空文件不算证据`)
}

function rejectTooLarge(f) {
  const name = f?.name || '未命名文件'
  failure.value = {
    name,
    error: `超过 ${props.maxMB}MB 上限`,
    fix: '压缩后重传；>100MB 的分片上传留 D2',
  }
  ElMessage.warning(`「${name}」超过 ${props.maxMB}MB，已跳过`)
}

async function addFiles(files) {
  if (props.readonly) return
  const arr = [...(files || [])]
  if (!arr.length) return

  for (const f of arr) {
    if (busy.value) {
      ElMessage.info('上一个文件还在处理中，请稍候再选')
      break
    }
    if (!f || f.size === 0) {
      rejectEmpty(f)
      continue
    }
    if (f.size > maxBytes.value) {
      rejectTooLarge(f)
      continue
    }

    busy.value = true
    try {
      if (uploadEnabled.value) await uploadOne(f)
      else await localOne(f)
    } finally {
      busy.value = false
      progress.value = null
    }
  }
}

/** 未绑定 project/target 时（其他页面复用）：只算本地 SHA256，保持向后兼容。 */
async function localOne(f) {
  setProgress(0, `计算本地 SHA256 · ${f.name}`)
  try {
    const sha256 = await sha256File(f, (p) => {
      setProgress(p * 100, `计算本地 SHA256 · ${f.name}`)
    })
    const item = {
      name: f.name,
      size: f.size,
      type: f.type || '',
      sha256,
      at: now(),
      source: 'local',
    }
    emit('update:modelValue', [...list.value, item])
    failure.value = null
    ElMessage.success(`「${f.name}」SHA256 已计算（仅本地，未上传）`)
  } catch (e) {
    failure.value = {
      name: f.name,
      error: '计算哈希失败：' + (e?.message || '未知错误'),
      fix: '需要 https 或 localhost 环境（WebCrypto 只在安全上下文可用）',
    }
    ElMessage.error('计算哈希失败：' + (e?.message || '未知错误'))
  }
}

/** 提交链路：本地算 SHA256 → 上传 → 服务端复算，成功后才加入列表。 */
async function uploadOne(f) {
  const phases = {
    hash: '计算本地 SHA256',
    upload: '上传并等待服务端复算',
    done: '服务端复算完成',
  }
  setProgress(0, `${phases.hash} · ${f.name}`)

  const r = await uploadEvidence({
    project: props.project,
    candidate: props.candidate,
    target: props.target,
    file: f,
    onProgress: (percent, phase) => {
      setProgress(percent, `${phases[phase] || '处理中'} · ${f.name}`)
    },
  })

  if (!r.ok) {
    const fix = (r.fixes || [])[0] || ''
    failure.value = { name: f.name, error: r.error || '上传失败', fix }
    ElMessage.error(`上传失败：${r.error || '未知错误'}`)
    return
  }

  const d = r.data || {}
  const item = {
    name: d.orig_name || f.name,
    size: Number(d.size ?? f.size),
    type: f.type || '',
    sha256: d.sha256 || '', // 权威哈希：以服务端复算结果为准
    local_sha256: r.local_sha256 || '',
    at: d.at || now(),
    source: 'server',
    evidence_id: d.evidence_id || d.id || '',
    project: d.project || props.project,
    candidate: d.candidate || props.candidate,
    target: d.target || props.target,
    idempotent: !!d.idempotent,
  }

  const next = [...list.value]
  const idx = next.findIndex((x) => isServer(x) && x.evidence_id && x.evidence_id === item.evidence_id)
  if (idx >= 0) next[idx] = { ...next[idx], ...item }
  else next.push(item)
  emit('update:modelValue', next)
  failure.value = null
  emit('uploaded', item)

  if (d.idempotent) {
    ElMessage.info('已存在，复用同一条证据')
  } else {
    ElMessage.success(`已上传：服务端复算 SHA256 一致（${item.evidence_id}）`)
  }
}

async function verifyOne(e) {
  if (!e?.evidence_id || verifying.value) return
  verifying.value = e.evidence_id
  try {
    const r = await verifyEvidence(e.evidence_id)
    if (!r.ok) {
      ElMessage.error('复算失败：' + (r.error || '未知错误'))
      return
    }
    const computed = r.data?.computed_sha256 || ''
    const match = r.data?.match === true
    const next = [...list.value]
    const idx = next.findIndex((x) => x?.evidence_id === e.evidence_id)
    if (idx >= 0) next[idx] = { ...next[idx], verified: match, computed_sha256: computed }
    emit('update:modelValue', next)
    if (match) ElMessage.success(`复算一致：${computed.slice(0, 12)}…`)
    else ElMessage.error(`复算不一致：服务端=${computed}，存证=${e.sha256}`)
  } finally {
    verifying.value = ''
  }
}

function onPick(ev) {
  const files = ev.target.files
  addFiles(files)
  ev.target.value = ''
}

function onDrop(ev) {
  if (busy.value) return
  addFiles(ev.dataTransfer.files)
}

function removeAt(i) {
  const next = [...list.value]
  next.splice(i, 1)
  emit('update:modelValue', next)
}
</script>

<style scoped>
.ev-drop {
  border: 1px dashed #c7d2e4; border-radius: 8px; padding: 14px; text-align: center;
  cursor: pointer; background: #fbfcfe; transition: border-color .15s;
}
.ev-drop:hover { border-color: #2563eb; }
.ev-drop.is-busy { cursor: progress; opacity: .7; }
.ev-t { font-size: 13px; margin-top: 6px; }
.ev-d { font-size: 11.5px; color: #9ca3af; margin-top: 3px; }
.ev-progress {
  margin-top: 8px; border: 1px solid var(--ah-border); border-radius: 8px;
  background: #f8fafc; padding: 7px 10px;
}
.ev-progress-h {
  display: flex; align-items: center; gap: 8px;
  font-size: 11.5px; color: #475569; margin-bottom: 5px;
}
.ev-progress-t { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.ev-list { margin-top: 8px; display: flex; flex-direction: column; gap: 6px; }
.ev-item {
  display: flex; align-items: flex-start; gap: 10px;
  border: 1px solid var(--ah-border); border-radius: 8px; padding: 7px 10px; background: #fff;
}
.ev-item > .el-icon { margin-top: 2px; flex: 0 0 auto; }
.ev-main { flex: 1; min-width: 0; }
.ev-name { font-size: 12.5px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.ev-meta { font-size: 11px; color: #9ca3af; margin-top: 2px; }
.ev-sep { margin: 0 4px; }
.ev-id { color: #6b7280; }
.ev-hash { margin-top: 3px; font-size: 10.5px; line-height: 1.35; }
.ev-hash-k { color: #94a3b8; margin-right: 5px; }
.ev-sha { color: #334155; word-break: break-all; }
.ev-local { margin-top: 2px; font-size: 10.5px; color: #94a3b8; word-break: break-all; }
.ev-eq { color: #15803d; margin-left: 5px; }
.ev-ne { color: #b91c1c; margin-left: 5px; }
.ev-problems {
  margin-top: 8px; display: flex; align-items: flex-start; gap: 6px;
  font-size: 12px; color: #b45309; background: #fffbeb; border: 1px solid #fde68a;
  border-radius: 6px; padding: 6px 10px;
}
.ev-problems > .el-icon { margin-top: 2px; flex: 0 0 auto; }
.ev-problem-main { min-width: 0; line-height: 1.5; }
.ev-fix { margin-top: 2px; color: #92400e; word-break: break-all; }
</style>
