<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>审计日志</b>
        <span class="sub">append-only · 谁 / 何时 / 对什么 / 改了什么</span>
        <span class="right"><el-tag size="small" type="info" effect="plain">前端只读演示</el-tag></span>
      </div>

      <el-tabs v-model="tab">
        <el-tab-pane label="全局流水" name="all">
          <div class="row" style="margin-bottom: 10px; flex-wrap: wrap; gap: 8px">
            <el-select v-model="actor" size="small" placeholder="按执行者" clearable style="width: 150px">
              <el-option v-for="a in actors" :key="a" :label="a" :value="a" />
            </el-select>
            <el-select v-model="actionType" size="small" placeholder="动作类型" clearable style="width: 140px">
              <el-option v-for="c in cats" :key="c" :label="c" :value="c" />
            </el-select>
            <span class="spacer"></span>
            <span class="hint">显示 {{ filtered.length }} / 全部 {{ rows.length }} 条</span>
          </div>

          <el-table :data="filtered" size="small" max-height="430">
            <el-table-column prop="at" label="时间" width="150" />
            <el-table-column label="执行者" width="110">
              <template #default="{ row }">
                <el-tag
                  size="small"
                  :type="row.actor.includes('AI') ? 'warning' : row.actor === '系统' ? 'info' : ''"
                  effect="plain"
                >
                  {{ row.actor }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column prop="role" label="角色" width="85" />
            <el-table-column label="动作类型" width="100">
              <template #default="{ row }">
                <el-tag size="small" :type="catTag(row.action)" effect="plain">{{ catOf(row.action) }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column label="事件" width="180">
              <template #default="{ row }"><span class="mono" style="font-size: 12px">{{ row.action }}</span></template>
            </el-table-column>
            <el-table-column prop="target" label="对象" width="160" />
            <el-table-column prop="detail" label="说明" min-width="260" show-overflow-tooltip />
            <template #empty>
              <EmptyState title="没有符合条件的事件" desc="清空执行者或动作类型筛选，或确认审计是否已开启" />
            </template>
          </el-table>
        </el-tab-pane>

        <el-tab-pane :label="'按对象追溯（' + groups.length + '）'" name="object">
          <div class="hint" style="margin-bottom: 10px">
            按对象聚合，同一对象的全部事件收在一条时间线上：<b>谁提的、谁修的、谁签的</b>。
            缺少的环节明确写“未发生”，不做推测；要追到底，点开对象看时间线顺序。
          </div>

          <el-collapse v-model="openTargets">
            <el-collapse-item v-for="g in groups" :key="g.target" :name="g.target">
              <template #title>
                <div class="row" style="width: 100%; gap: 8px">
                  <el-tag size="small" type="info" effect="plain">{{ g.type }}</el-tag>
                  <b class="mono" style="font-size: 12.5px">{{ g.target }}</b>
                  <span v-if="g.name && g.name.replace(/\s/g, '') !== g.target.replace(/\s/g, '')" class="hint" style="overflow: hidden; text-overflow: ellipsis; white-space: nowrap">{{ g.name }}</span>
                  <span class="spacer"></span>
                  <span class="hint">{{ g.items.length }} 个事件</span>
                </div>
              </template>

              <div class="grid g3" style="margin-bottom: 10px">
                <div class="trace-box">
                  <div class="k">谁提的</div>
                  <div class="v">{{ g.proposed ? g.proposed.actor : '未发生' }}</div>
                  <div class="hint">{{ g.proposed ? g.proposed.action + ' · ' + g.proposed.at : '该对象没有提出/登记事件' }}</div>
                </div>
                <div class="trace-box">
                  <div class="k">谁修的</div>
                  <div class="v">{{ g.fixed ? g.fixed.actor : '未发生' }}</div>
                  <div class="hint">{{ g.fixed ? g.fixed.action + ' · ' + g.fixed.at : '没有修复事件，未闭环' }}</div>
                </div>
                <div class="trace-box">
                  <div class="k">谁签的</div>
                  <div class="v">{{ g.signed ? g.signed.actor : '未发生' }}</div>
                  <div class="hint">{{ g.signed ? g.signed.action + ' · ' + g.signed.at : '没有签字事件，结论未生效' }}</div>
                </div>
              </div>

              <el-timeline>
                <el-timeline-item
                  v-for="(e, i) in g.items"
                  :key="g.target + '-' + i + '-' + e.at"
                  :timestamp="e.at"
                  placement="top"
                  :type="tlType(e.action)"
                  :hollow="tlType(e.action) === 'info'"
                >
                  <div class="row" style="gap: 6px; flex-wrap: wrap">
                    <span class="mono" style="font-size: 12px">{{ e.action }}</span>
                    <el-tag size="small" effect="plain">{{ e.actor }}</el-tag>
                    <el-tag size="small" type="info" effect="plain">{{ e.role }}</el-tag>
                  </div>
                  <div class="hint" style="margin-top: 2px">{{ e.detail }}</div>
                </el-timeline-item>
              </el-timeline>
            </el-collapse-item>
          </el-collapse>

          <EmptyState v-if="!groups.length" title="暂无对象事件" desc="审计尚未产生记录，或对象字段为空" />
        </el-tab-pane>
      </el-tabs>
    </div>

    <div class="card">
      <div class="card-h">
        <b>登录审计</b>
        <span class="sub">时间 / 账号 / 角色 / 来源 IP / 结果</span>
        <span class="right"><el-tag size="small" type="warning" effect="dark">演示数据</el-tag></span>
      </div>
      <el-table :data="logins" size="small">
        <el-table-column prop="at" label="时间" width="160" />
        <el-table-column label="账号" width="120">
          <template #default="{ row }"><span class="mono">{{ row.account }}</span></template>
        </el-table-column>
        <el-table-column prop="role" label="角色" width="110" />
        <el-table-column label="来源 IP（演示）" width="150">
          <template #default="{ row }"><span class="mono">{{ row.ip }}</span></template>
        </el-table-column>
        <el-table-column label="结果" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.ok ? 'success' : 'danger'" effect="plain">{{ row.ok ? '成功' : '失败' }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明" min-width="280" />
      </el-table>
      <div class="hint" style="margin-top: 8px">
        <b>演示数据</b>：账号、IP、失败次数均为本地构造，不代表真实登录来源，也不能作为安全事件证据。
        真实实现由服务端记录登录结果，与操作审计进入同一 append-only 流。
      </div>
    </div>

    <div class="grid g2" style="margin-top: 12px">
      <div class="card">
        <div class="card-h"><b>审计事件清单</b><span class="sub">不可改、不可删</span></div>
        <div class="hint" style="line-height: 2">
          submission.created / rejected（含原因）<br />
          finding.opened / fixed / reverified / disputed / closed / waived<br />
          evidence.read（谁读了什么，含 AI）<br />
          candidate.frozen / superseded<br />
          gate.evaluated / signature.created / waiver.granted / waiver.expired<br />
          standards.read / llm.invoked
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>AI 调用留痕</b><span class="sub">为什么要有</span></div>
        <el-table :data="llm" size="small">
          <el-table-column prop="k" label="字段" width="120" />
          <el-table-column prop="v" label="内容" min-width="220" />
        </el-table>
        <div class="hint" style="margin-top: 8px">
          没有这行记录，「这个结论是 AI 想的」就无法复核，也无法统计「AI 提的假设有多少被证实」。
        </div>
      </div>
    </div>

    <div class="card" style="margin-top: 12px">
      <div class="hint">
        审计事件 <b>append-only</b>：前端只读，不可修改、不可删除；更正通过追加新事件表达，不覆盖历史。
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, ref, watch } from 'vue'
import { audit as seedAudit, deliverables, findings, gates, waivers } from '@/data/mock'
import { app } from '@/stores/app'
import EmptyState from '@/components/EmptyState.vue'

const tab = ref('all')
const actor = ref('')
const actionType = ref('')
const openTargets = ref([])

const rows = computed(() => {
  const seen = new Set()
  return [...app.audit, ...seedAudit]
    .filter((e) => {
      const key = `${e.at}|${e.actor}|${e.action}|${e.target}`
      if (seen.has(key)) return false
      seen.add(key)
      return true
    })
    .slice()
    .sort((a, b) => b.at.localeCompare(a.at))
})

const actors = computed(() => [...new Set(rows.value.map((e) => e.actor))])

function catOf(action) {
  if (action.startsWith('finding.') || action === '新增缺口') return '缺口'
  if (action.startsWith('evidence.')) return '证据'
  if (action.startsWith('submission.')) return '提交'
  if (action.startsWith('candidate.')) return '候选'
  if (action.startsWith('signature.')) return '签字'
  if (action.startsWith('waiver.')) return '豁免'
  if (action.startsWith('gate.') || action === '未通过' || action === '通过') return '门禁'
  if (action.startsWith('standards.')) return '标准'
  if (action === '导出') return '导出'
  if (action.startsWith('notification.')) return '消息'
  if (action.startsWith('auth.')) return '登录'
  return '其他'
}

function catTag(action) {
  return {
    缺口: 'danger',
    证据: 'success',
    提交: 'warning',
    候选: 'info',
    签字: 'danger',
    豁免: 'warning',
    门禁: 'danger',
    标准: 'info',
    导出: '',
    消息: 'info',
    登录: 'info',
    其他: 'info',
  }[catOf(action)]
}

const cats = computed(() => [...new Set(rows.value.map((e) => catOf(e.action)))])

const filtered = computed(() =>
  rows.value.filter(
    (e) => (!actor.value || e.actor === actor.value) && (!actionType.value || catOf(e.action) === actionType.value),
  ),
)

function targetType(t) {
  if (/^F-/.test(t)) return '缺口'
  if (/^GATE-/.test(t)) return '门禁'
  if (/^W-/.test(t)) return '豁免'
  if (/^S-/.test(t)) return '签字'
  if (/^SUB-/.test(t)) return '提交'
  if (/^EV-/.test(t)) return '证据'
  if (/^C-/.test(t)) return '候选'
  if (/^PACK-/.test(t)) return '标准包'
  if (/^D-/.test(t)) return '交付物'
  return '其他'
}

function targetName(t) {
  const f = findings.find((x) => x.id === t)
  if (f) return f.title
  const g = gates.find((x) => x.id === t)
  if (g) return g.item
  const w = waivers.find((x) => x.id === t)
  if (w) return w.reason
  const d = deliverables.find((x) => x.id === t)
  if (d) return d.name
  if (t === '验收包 (草案)') return '导出草案（报告 + 缺口清单 + manifest）'
  return ''
}

const PROPOSE = ['finding.opened', 'waiver.requested', 'gate.evaluated', 'candidate.frozen', 'evidence.created', 'submission.created']
const FIX = ['finding.fixed']

function tlType(action) {
  const c = catOf(action)
  if (c === '缺口' || c === '签字' || c === '门禁') return 'danger'
  if (c === '提交' || c === '豁免') return 'warning'
  if (c === '证据' || c === '候选') return 'success'
  return 'info'
}

const groups = computed(() => {
  const map = new Map()
  for (const e of rows.value) {
    if (!e.target) continue
    if (!map.has(e.target)) map.set(e.target, [])
    map.get(e.target).push(e)
  }
  return [...map.entries()]
    .map(([target, items]) => ({
      target,
      items,
      type: targetType(target),
      name: targetName(target),
      proposed: items.find((e) => PROPOSE.includes(e.action) || e.action === '新增缺口' || e.action === '未通过') || null,
      fixed: items.find((e) => FIX.includes(e.action)) || null,
      signed: items.find((e) => e.action === 'signature.created') || null,
    }))
    .sort((a, b) => b.items[0].at.localeCompare(a.items[0].at))
})

// 首次切到「按对象追溯」时，默认展开最能说明“谁提的 / 谁修的”的对象
watch(tab, (v) => {
  if (v !== 'object' || openTargets.value.length) return
  const best = groups.value.find((g) => g.proposed && g.fixed) || groups.value[0]
  if (best) openTargets.value = [best.target]
})

const logins = [
  { at: '2026-12-08 17:41', account: 'admin', role: '验收方', ip: '10.20.31.14', ok: true, note: '本机演示登录（会话 30 分钟闲置登出）' },
  { at: '2026-12-08 17:40', account: 'admin', role: '验收方', ip: '10.20.31.14', ok: false, note: '密码错误（第 1 次，统一提示不暴露账号是否存在）' },
  { at: '2026-12-08 16:59', account: 'dev', role: '开发', ip: '10.20.31.77', ok: false, note: '密码连续错误 3 次 → 临时锁定（演示：刷新解除）' },
  { at: '2026-12-08 15:22', account: 'wb', role: '白盒', ip: '10.20.31.51', ok: true, note: '正常登录' },
  { at: '2026-12-08 14:05', account: 'bb', role: '黑盒', ip: '10.20.31.52', ok: true, note: '正常登录' },
  { at: '2026-12-07 23:02', account: '（未知）', role: '—', ip: '203.0.113.8', ok: false, note: '账号不存在 · 与密码错误返回同一提示' },
  { at: '2026-12-07 23:01', account: 'admin', role: '验收方', ip: '203.0.113.8', ok: false, note: '密码错误（第 3 次，临时锁定）' },
]

const llm = [
  { k: '模型', v: 'local-qwen-14b / rev 2026-11-20' },
  { k: 'prompt 哈希', v: 'sha256:9f2c…a71e' },
  { k: '输入证据', v: 'EV-0130 / EV-0131 / EV-0132' },
  { k: '输出哈希', v: 'sha256:31ab…c902' },
  { k: '时间', v: '2026-12-08 09:08:21' },
  { k: '结论是否采用', v: '否（仅作假设，判定由规则产生）' },
]
</script>

<style scoped>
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
.trace-box .hint {
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}
</style>
