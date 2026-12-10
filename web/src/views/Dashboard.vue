<template>
  <div>
    <div class="grid g5">
      <div class="kpi" :class="kpi.p0open ? 'bad' : 'ok'">
        <div class="k"><el-icon><Warning /></el-icon>P0 未清零</div>
        <div class="v">{{ kpi.p0open }}<small>条</small></div>
        <div class="f">{{ p0List.join(" / ") }}</div>
      </div>
      <div class="kpi">
        <div class="k"><el-icon><Grid /></el-icon>能力覆盖（L3+）</div>
        <div class="v">{{ Math.round(kpi.coverage * 100) }}%</div>
        <div class="f">{{ kpi.covered }} / {{ kpi.capabilities }} 条能力</div>
      </div>
      <div class="kpi warn">
        <div class="k"><el-icon><DocumentChecked /></el-icon>证据完整率</div>
        <div class="v">{{ Math.round(kpi.evidenceRate * 100) }}%</div>
        <div class="f">目标 ≥ 95% · 缺 4 条</div>
      </div>
      <div class="kpi" :class="kpi.gatesPass === kpi.gatesAll ? 'ok' : 'warn'">
        <div class="k"><el-icon><CircleCheck /></el-icon>门禁通过</div>
        <div class="v">{{ kpi.gatesPass }}<small>/{{ kpi.gatesAll }}</small></div>
        <div class="f">G2 质量 · G4 交付未达标</div>
      </div>
      <div class="kpi">
        <div class="k"><el-icon><Odometer /></el-icon>体检分</div>
        <div class="v">{{ kpi.score }}<small>/100</small></div>
        <div class="f">不放行依据，仅供趋势</div>
      </div>
    </div>

    <div class="grid g2" style="margin-top: 12px; grid-template-columns: 1.15fr 1fr">
      <div class="card">
        <div class="card-h">
          <b>缺口按领域分布</b>
          <span class="sub">共 {{ kpi.findings }} 条 · 未闭环 {{ kpi.open }} 条</span>
          <span class="right"><el-button size="small" text @click="$router.push('/findings')">进入账本 →</el-button></span>
        </div>
        <div class="bars">
          <div v-for="d in byDomain" :key="d.domain" class="bar-row">
            <span class="muted">{{ d.domain }}</span>
            <span class="bar-track">
              <span
                class="bar-fill"
                :class="d.p0 ? 'bad' : d.n >= 3 ? 'warn' : ''"
                :style="{ width: Math.max(4, (d.n / maxDomain) * 100) + '%' }"
              ></span>
            </span>
            <span class="muted">{{ d.n }} 条</span>
          </div>
        </div>
      </div>

      <div class="card">
        <div class="card-h">
          <b>横切域覆盖</b>
          <span class="sub">12 个域逐格必答</span>
        </div>
        <div style="display: flex; flex-wrap: wrap; gap: 8px">
          <el-tag
            v-for="x in crossDomains"
            :key="x.id"
            size="small"
            :type="x.ok === 'yes' ? 'success' : x.ok === 'partial' ? 'warning' : 'danger'"
            :effect="x.ok === 'no' ? 'dark' : 'light'"
          >
            {{ x.name }}<span v-if="x.note" style="opacity: .75"> · {{ x.note }}</span>
          </el-tag>
        </div>
        <div class="hint" style="margin-top: 10px">
          缺失 2 个：消息与通知（P0）、数据生命周期。横切域不属于任何页面，按页面分工必然漏——所以必须逐格回答。
        </div>
      </div>
    </div>

    <div class="grid g2" style="margin-top: 12px; grid-template-columns: 1fr 1.15fr">
      <div class="card">
        <div class="card-h"><b>门禁红绿灯</b><span class="sub">G1 设计 → G5 上线</span></div>
        <el-table :data="gates" size="small" :show-header="false">
          <el-table-column prop="id" width="76" />
          <el-table-column>
            <template #default="{ row }">
              <div>{{ row.item }}</div>
              <div class="muted" style="font-size: 12px">{{ row.note || row.judge }}</div>
            </template>
          </el-table-column>
          <el-table-column width="88" align="right">
            <template #default="{ row }">
              <el-tag
                size="small"
                :type="row.result === '达标' ? 'success' : row.result === '未执行' ? 'info' : 'danger'"
                :effect="row.result === '达标' ? 'light' : 'plain'"
              >{{ row.result }}</el-tag>
            </template>
          </el-table-column>
        </el-table>
        <div class="hint" style="margin-top: 8px">
          P0 未清零 + 证据完整率 89% + Docker 未构建 → <b style="color: var(--ah-danger)">不可放行</b>
        </div>
      </div>

      <div class="card">
        <div class="card-h">
          <b>待我处理</b>
          <span class="right"><el-button size="small" text @click="$router.push('/audit')">审计日志 →</el-button></span>
        </div>
        <div v-for="t in todos" :key="t.t" class="row" style="padding: 7px 0; border-bottom: 1px dashed #eef1f6">
          <el-tag size="small" :type="t.type" effect="plain">{{ t.kind }}</el-tag>
          <span style="font-size: 13px">{{ t.t }}</span>
          <span class="spacer"></span>
          <span class="muted" style="font-size: 12px">{{ t.at }}</span>
        </div>
        <div class="hint" style="margin-top: 8px">
          最近 24h：3 次拒收（2 次 422、1 次 403）——AI 提交的校验确实在起作用。
        </div>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed } from 'vue'
import { audit, capabilities, crossDomains, findings, gates, kpi } from '@/data/mock'

const maxDomain = computed(() => {
  const m = {}
  findings.forEach((f) => (m[f.module] = (m[f.module] || 0) + 1))
  return Math.max(...Object.values(m))
})

const byDomain = computed(() => {
  const m = {}
  findings.forEach((f) => {
    if (!m[f.module]) m[f.module] = { domain: f.module, n: 0, p0: 0 }
    m[f.module].n += 1
    if (f.sev === 'P0' && f.status !== '已关闭' && f.status !== '已豁免') m[f.module].p0 += 1
  })
  return Object.values(m).sort((a, b) => b.n - a.n)
})

const p0List = computed(() =>
  findings.filter((f) => f.sev === 'P0' && !['已关闭', '已豁免'].includes(f.status)).map((f) => f.id),
)

const todos = [
  { kind: 'P0', type: 'danger', t: 'F-0004 消息中心：未分配责任人', at: '今天' },
  { kind: '待复验', type: 'warning', t: 'F-0001 忘记密码 / F-0002 下一组：等复验', at: '今天' },
  { kind: '豁免', type: 'warning', t: 'W-0001 中文路径注册：23 天后到期', at: '12-31' },
  { kind: '证据', type: 'info', t: 'GATE-03 证据完整率 89%，缺 4 条', at: '今天' },
]

// 供模板使用（避免未使用变量告警）
void audit
void capabilities
</script>
