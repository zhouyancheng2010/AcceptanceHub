<template>
  <div>
    <!-- 顶部：一句话 + 当前角色 -->
    <div class="card">
      <div class="card-h">
        <b>我的待办</b>
        <span class="sub">这里只看和你有关的事</span>
        <span class="right row" style="gap: 8px">
          <el-tag size="small" effect="plain">当前角色：{{ roleText }}</el-tag>
          <el-tag v-if="isPreviewing" size="small" type="warning" effect="dark">
            预览中：以 {{ previewRoleText }} 角色查看
          </el-tag>
          <el-tag v-if="isClient" size="small" type="info" effect="plain">只读：本页只有跳转，没有写操作</el-tag>
        </span>
      </div>

      <div class="hint">{{ roleHint }}</div>

      <div class="chips">
        <span v-for="g in groups" :key="g.key" class="chip">
          <span class="muted">{{ g.title }}</span>
          <b :class="g.count ? 'chip-num' : 'chip-zero'">{{ g.count }}</b>
        </span>
        <span class="spacer"></span>
        <span class="hint">共 {{ totalCount }} 项待办 · 先处理阻断项，再处理整改项</span>
      </div>
    </div>

    <!-- 按角色分组：每组一张卡 + 数量 + 表格（空则「暂无」） -->
    <div v-if="groups.length" class="grid g2" style="margin-top: 12px">
      <div
        v-for="(g, i) in groups"
        :key="g.key"
        class="card"
        :style="groups.length % 2 === 1 && i === groups.length - 1 ? 'grid-column: 1 / -1' : ''"
      >
        <div class="card-h">
          <b>{{ g.title }}</b>
          <span class="sub">
            {{ g.sub }}<template v-if="g.count > g.rows.length"> · 仅显示前 {{ g.rows.length }} 条</template>
          </span>
          <span class="right">
            <el-tag size="small" :type="g.count ? g.tagType : 'info'" effect="plain">{{ g.count }} 项</el-tag>
          </span>
        </div>

        <el-table :data="g.rows" size="small">
          <el-table-column v-if="app.showCodes" prop="id" label="编号" width="92" class-name="mono" />
          <el-table-column label="事项" min-width="230">
            <template #default="{ row }">
              <div class="t" :title="row.title">{{ row.title }}</div>
              <div v-if="row.note" class="muted n" :title="row.note">{{ row.note }}</div>
            </template>
          </el-table-column>
          <el-table-column label="标记" width="94">
            <template #default="{ row }">
              <span class="pill" :class="'pill-' + (row.tagType || 'info')">{{ row.tag }}</span>
            </template>
          </el-table-column>
          <el-table-column label="操作" width="92" align="right">
            <template #default="{ row }">
              <el-button size="small" type="primary" text @click="$router.push(row.to + (row.to === '/findings' && row.id ? '?id=' + row.id : ''))">去处理</el-button>
            </template>
          </el-table-column>
          <template #empty>
            <EmptyState title="暂无" :desc="g.empty" />
          </template>
        </el-table>
      </div>
    </div>

    <div v-else class="card" style="margin-top: 12px">
      <EmptyState title="暂无" desc="当前角色没有配置待办分组，可在「设置与权限」确认角色。" />
    </div>

    <!-- 底部：角色说明（能看 / 能写 / 禁止） -->
    <div class="card" style="margin-top: 12px">
      <div class="card-h">
        <b>角色说明</b>
        <span class="sub">这个角色能看什么、能写什么、不能做什么</span>
        <span class="right hint">红线：越权写结论一律 403</span>
      </div>
      <el-table :data="roleRows" size="small" :row-class-name="roleRowClass">
        <el-table-column prop="role" label="角色" width="164">
          <template #default="{ row }">
            <span class="row" style="gap: 6px">
              <b>{{ row.role }}</b>
              <el-tag v-if="row.key === role" size="small" type="primary" effect="plain">当前</el-tag>
            </span>
          </template>
        </el-table-column>
        <el-table-column prop="see" label="能看" min-width="222" show-overflow-tooltip />
        <el-table-column prop="write" label="能写" min-width="222" show-overflow-tooltip />
        <el-table-column prop="ban" label="禁止" min-width="222" show-overflow-tooltip />
      </el-table>
    </div>
  </div>
</template>

<script setup>
import { computed, onMounted } from 'vue'
import EmptyState from '@/components/EmptyState.vue'
import { app, effectiveRole, isPreviewing, isClient } from '@/stores/app'
import { findings, gates, waivers, deliverables, signatures, kpi } from '@/data/mock'
import { tasks, dispatches } from '@/data/tasks'
import { workspace } from '@/stores/workspace'
import { orders as orderItems, loadOrders } from '@/stores/orders'

/** 每组最多展示几行（其余靠数量标签体现，避免一屏看不完） */
const SHOW_MAX = 4

/** 已闭环状态：不算「待办」 */
const CLOSED = ['已关闭', '已豁免']

/** 白盒负责的探测器面：技术类检查（黑盒 / 验收方的人工派单不算） */
const TECHNICAL = ['api-surface', 'web-surface', 'runtime-probe', 'package-audit', 'doc-claim']

const ROLE_LABEL = {
  admin: '管理员',
  qs: '验收方',
  dev: '开发',
  wb: '白盒',
  bb: '黑盒',
  client: '甲方（只读）',
}

const role = effectiveRole
onMounted(() => {
  // 从服务端补齐真实工单；失败时静默（页面对离线有单独提示）
  loadOrders().catch(() => {})
})

const roleText = computed(() => ROLE_LABEL[role.value] || role.value || '未知角色')
const previewRoleText = computed(() => ROLE_LABEL[app.previewRole] || app.previewRole || '—')

const roleHint = computed(() => {
  switch (role.value) {
    case 'admin':
      return '你是管理员：验收方的活你都能接，另外负责账号、邀请码与角色预览。下面四组按「签字 → 豁免 → P0 → 门禁」排列。'
    case 'qs':
      return '你是验收方：只看结论是否可信、证据是否齐套，负责签字、豁免审批与争议裁决；不替开发改代码。'
    case 'dev':
      return '你是开发：只看分给你的缺口，修完提交修复证据并换新候选版本，等复验通过才算闭环。'
    case 'wb':
      return '你是白盒：只看派给你的技术类检查（接口 / 运行探测 / 交付物审计），回填证据即完成；不写判定结论。'
    case 'bb':
      return '你是黑盒：只看派给你的功能类检查和你判「卡住」的任务；不读实现、不写技术结论。'
    case 'client':
      return '你是甲方：只读。这里只汇总进度、验收包与整改单，所有「去处理」都只跳转查看，不提供任何写操作。'
    default:
      return '当前角色没有专属待办。'
  }
})

const sevRank = { P0: 0, P1: 1, P2: 2, P3: 3 }
const sevType = (sev) => (sev === 'P0' ? 'danger' : sev === 'P1' ? 'warning' : 'info')

const openFindings = computed(() => findings.filter((f) => !CLOSED.includes(f.status)))
const p0Findings = computed(() => openFindings.value.filter((f) => f.sev === 'P0'))
const sortedOpen = computed(() =>
  [...openFindings.value].sort((a, b) => (sevRank[a.sev] ?? 9) - (sevRank[b.sev] ?? 9)),
)

/** 已用有效签字覆盖的候选（被新版本取代的签字不算） */
const signedCandidates = computed(
  () => new Set(signatures.filter((s) => s.status !== '已被新版本取代').map((s) => s.candidate)),
)

/** 待签字：已冻结、且没有有效签字的候选版本 */
const pendingSign = computed(() =>
  workspace.candidates.filter((c) => c.status === '冻结' && !signedCandidates.value.has(c.id)),
)

const pendingWaivers = computed(() =>
  waivers.filter((w) => w.status !== '生效' || String(w.approvedBy || '').includes('待')),
)

const failedGates = computed(() => gates.filter((g) => g.result !== '达标'))

/** 开发：owner 含「开发」或「未分配」且未闭环 */
const devFindings = computed(() =>
  sortedOpen.value.filter((f) => String(f.owner).includes('开发') || f.owner === '未分配'),
)
/** 开发：已提交修复、等复验 */
const submittedFindings = computed(() => findings.filter((f) => f.status === '待复验'))

/** 白盒：派给我的技术类检查，还没回填 */
const wbUnfilled = computed(() =>
  dispatches.filter((d) => TECHNICAL.includes(d.to) && d.status === '未回填'),
)
/** 白盒：我提交被拒收的项 */
const wbRejected = computed(() =>
  dispatches.filter((d) => TECHNICAL.includes(d.to) && d.status === '拒收'),
)

/** 黑盒：派给我、尚未有效回填（拒收 = 退回我重交，仍在待办里） */
const bbUnfilled = computed(() =>
  dispatches.filter((d) => String(d.to).includes('黑盒') && d.status !== '已回填'),
)
/** 黑盒：我判「卡住」、待跟进 */
const stuckTasks = computed(() => tasks.filter((t) => t.result === '卡住'))

/** 甲方：待下载的验收包（已接收的交付物） */
const receivedPacks = computed(() => deliverables.filter((d) => d.status === '已接收'))

const cut = (list) => list.slice(0, Math.max(SHOW_MAX, 50))

// BB-04：来自后端的真实工单（按当前角色过滤承接角色）
const myOrders = computed(() => {
  const r = role.value
  return (orderItems.value || []).filter((o) => {
    if (r === 'admin' || r === 'qs') return true
    return (o.assignee_role || 'dev') === r
  })
})

const groups = computed(() => {
  if (role.value === 'admin' || role.value === 'qs') {
    const signRows = cut(pendingSign.value).map((c) => ({
      id: c.id,
      title: `候选 ${c.version} 待签字确认`,
      note: `SHA ${String(c.sha).slice(0, 12)}… · 构建 ${c.builtAt} · ${c.env}`,
      tag: '待签字',
      tagType: 'warning',
      to: '/signatures',
    }))
    const waiverRows = cut(pendingWaivers.value).map((w) => ({
      id: w.id,
      title: `豁免 ${w.id}：${w.reason}`,
      note: `关联 ${w.finding} · 复审 ${w.due}（剩 ${w.daysLeft} 天）· 风险 ${w.risk}`,
      tag: w.status,
      tagType: 'warning',
      to: '/waivers',
    }))
    const p0Rows = cut(p0Findings.value).map((f) => ({
      id: f.id,
      title: f.title,
      note: `${f.sev} · ${f.module} · 责任人 ${f.owner} · 依据 ${f.rule}`,
      tag: f.status,
      tagType: f.status === '待复验' ? 'warning' : 'danger',
      to: '/findings',
    }))
    const gateRows = cut(failedGates.value).map((g) => ({
      id: g.id,
      title: g.item,
      note: `${g.stage} · 判据 ${g.judge}${g.note ? ' · ' + g.note : ''}`,
      tag: g.result,
      tagType: g.result === '未达标' ? 'danger' : 'info',
      to: '/gates',
    }))
    const orderRows = myOrders.value.slice(0, 8).map((o) => ({
      id: o.id,
      title: o.title,
      note: `${o.severity} · ${o.module || '未分类'} · 状态 ${o.status} · 承接 ${o.assignee_role || 'dev'}`,
      tag: o.status,
      tagType: o.status === 'verified' ? 'success' : o.status === 'rejected' ? 'danger' : 'warning',
      to: '/orders',
    }))

    const orderGroup = {
      key: 'orders',
      title: '分配给我的工单（来自服务端）',
      sub: '这些是后端真实工单：认领 → 提交证据 → 复验通过才算闭环',
      count: myOrders.value.length,
      rows: orderRows,
      tagType: 'warning',
      empty: '当前没有分配给该角色的工单。',
    }

    return [
      orderGroup,
      {
        key: 'sign',
        title: '待签字的候选',
        sub: '冻结 ≠ 可放行：要你签字的是「证据包哈希 + 候选版本 + 标准绑定」',
        count: pendingSign.value.length,
        rows: signRows,
        tagType: 'warning',
        empty: '没有待签字的候选。冻结新候选后，这里会出现待签条目。',
      },
      {
        key: 'waiver',
        title: '待审批的豁免',
        sub: '带期限的挂账，到期未复审自动回到 P0',
        count: pendingWaivers.value.length,
        rows: waiverRows,
        tagType: 'warning',
        empty: '暂无待审批豁免。',
      },
      {
        key: 'p0',
        title: 'P0 未闭环缺口',
        sub: 'P0 不清零不得签字；待复验也属于未闭环',
        count: p0Findings.value.length,
        rows: p0Rows,
        tagType: 'danger',
        empty: '暂无未闭环的 P0 缺口。',
      },
      {
        key: 'gate',
        title: '门禁未达标项',
        sub: 'G1 设计 → G5 上线，任一项不达标即阻断放行',
        count: failedGates.value.length,
        rows: gateRows,
        tagType: 'danger',
        empty: '全部门禁达标，可以进入签字流程。',
      },
    ]
  }

  if (role.value === 'dev') {
    const mine = cut(devFindings.value).map((f) => ({
      id: f.id,
      title: f.title,
      note: `${f.sev} · ${f.status} · ${f.module} · ${f.owner === '未分配' ? '待认领' : f.owner}`,
      tag: f.sev,
      tagType: sevType(f.sev),
      to: '/findings',
    }))
    const verify = cut(submittedFindings.value).map((f) => ({
      id: f.id,
      title: f.title,
      note: `修复版本 ${f.fixVer} · 证据 ${f.evidence.length} 个 · 等待验收方复验`,
      tag: '待复验',
      tagType: 'warning',
      to: '/findings',
    }))
    return [
      {
        key: 'mine',
        title: '分配给我的缺口',
        sub: '含「未分配」的待认领项：先认领，再修',
        count: devFindings.value.length,
        rows: mine,
        tagType: 'danger',
        empty: '没有分配给你的缺口。',
      },
      {
        key: 'verify',
        title: '我已提交待复验',
        sub: '修完要换新候选版本，旧证据不成立',
        count: submittedFindings.value.length,
        rows: verify,
        tagType: 'warning',
        empty: '暂无等待复验的提交。',
      },
    ]
  }

  if (role.value === 'wb') {
    const unfilled = cut(wbUnfilled.value).map((d) => ({
      id: d.id,
      title: d.check,
      note: `${d.method} · 派给 ${d.to} · 尚未回填证据`,
      tag: d.status,
      tagType: 'warning',
      to: '/dispatch',
    }))
    const rejected = cut(wbRejected.value).map((d) => ({
      id: d.id,
      title: d.check,
      note: `拒收原因：${d.reject || '证据不合规'} · ${d.at}`,
      tag: '拒收',
      tagType: 'danger',
      to: '/dispatch',
    }))
    return [
      {
        key: 'unfilled',
        title: '派给我未回填的技术类检查',
        sub: '接口 / 运行探测 / 交付物审计面：未回填即视为未检查',
        count: wbUnfilled.value.length,
        rows: unfilled,
        tagType: 'warning',
        empty: '技术类派单已全部回填。',
      },
      {
        key: 'rejected',
        title: '我提交被拒收的项',
        sub: '422：证据未绑定候选版本或缺少哈希，需重新提交',
        count: wbRejected.value.length,
        rows: rejected,
        tagType: 'danger',
        empty: '暂无被拒收的提交。',
      },
    ]
  }

  if (role.value === 'bb') {
    const unfilled = cut(bbUnfilled.value).map((d) => ({
      id: d.id,
      title: d.check,
      note: `${d.method} · 派给 ${d.to} · ${d.reject || '等待回填'}`,
      tag: d.status,
      tagType: d.status === '拒收' ? 'danger' : 'warning',
      to: '/dispatch',
    }))
    const stuck = cut(stuckTasks.value).map((t) => ({
      id: t.id,
      title: t.title,
      note: `关联缺口 ${t.finding || '—'} · 判据 ${t.judge}`,
      tag: t.level,
      tagType: sevType(t.level),
      to: '/tasks',
    }))
    return [
      {
        key: 'unfilled',
        title: '派给我未回填的检查',
        sub: '拒收 = 退回重交，仍算未回填',
        count: bbUnfilled.value.length,
        rows: unfilled,
        tagType: 'warning',
        empty: '派给我的检查已全部回填。',
      },
      {
        key: 'stuck',
        title: '我判「卡住」待跟进',
        sub: '卡住就是缺口：走不通的路径必须变成可追踪记录',
        count: stuckTasks.value.length,
        rows: stuck,
        tagType: 'danger',
        empty: '没有卡住的任务。',
      },
    ]
  }

  if (role.value === 'client') {
    const cascade = workspace.candidates.filter((c) => c.status === '冻结').length
    const progress = [
      {
        id: '—',
        title: `项目 ${workspace.projects.length} 个 · 候选版本 ${workspace.candidates.length} 个`,
        note: `已冻结 ${cascade} 个 · ${workspace.fromSeed ? '演示数据' : '本地保存'} · 更新 ${workspace.updatedAt ? workspace.updatedAt.slice(0, 10) : '—'}`,
        tag: '进度',
        tagType: 'info',
        to: '/projects',
      },
      {
        id: '—',
        title: `缺口 ${findings.length} 条，未闭环 ${openFindings.value.length} 条`,
        note: `P0 ${p0Findings.value.length} 条 · 证据完整率 ${Math.round(kpi.evidenceRate * 100)}% · 门禁 ${kpi.gatesPass}/${kpi.gatesAll} 达标`,
        tag: p0Findings.value.length ? 'P0 未清零' : '正常',
        tagType: p0Findings.value.length ? 'danger' : 'success',
        to: '/findings',
      },
    ]
    const firstProject = workspace.projects[0]
    if (firstProject) {
      progress.push({
        id: firstProject.id,
        title: firstProject.name,
        note: `阶段 ${firstProject.stage} · 候选 ${firstProject.candidate} · ${firstProject.note || firstProject.kind}`,
        tag: firstProject.blocking ? 'P0 阻塞' : firstProject.stage,
        tagType: firstProject.blocking ? 'danger' : 'info',
        to: '/projects',
      })
    }
    const packs = cut(receivedPacks.value).map((d) => ({
      id: d.id,
      title: d.name,
      note: `接收方 ${d.receiver} · ${d.kind} · SHA ${d.sha}`,
      tag: d.status,
      tagType: 'success',
      to: '/acceptance-letter',
    }))
    const rectifies = cut(sortedOpen.value).map((f) => ({
      id: f.id,
      title: f.title,
      note: `来源 ${f.module} · 责任人 ${f.owner} · 依据 ${f.rule}`,
      tag: f.sev,
      tagType: sevType(f.sev),
      to: '/findings',
    }))
    return [
      {
        key: 'progress',
        title: '当前进度',
        sub: '项目 / 候选 / 缺口，全部来自工作区与账本，不改任何记录',
        count: progress.length,
        rows: progress.slice(0, SHOW_MAX),
        tagType: 'info',
        empty: '工作区还没有项目。',
      },
      {
        key: 'pack',
        title: '待我下载的验收包',
        sub: '已接收的交付物与证据包，可打印 / 另存为 PDF',
        count: receivedPacks.value.length,
        rows: packs,
        tagType: 'success',
        empty: '暂无已接收的验收包。',
      },
      {
        key: 'rectify',
        title: '待我确认的整改单',
        sub: 'P0 优先；确认后由乙方提交整改证据再复验',
        count: openFindings.value.length,
        rows: rectifies,
        tagType: 'danger',
        empty: '没有待确认的整改项。',
      },
    ]
  }

  return []
})

const totalCount = computed(() => {
  // 按 id 去重：同一个缺口可能同时出现在「分配给我」和「待复验」两组
  const seen = new Set()
  for (const g of groups.value) for (const r of g.rows) if (r && r.id) seen.add(r.id)
  return seen.size
})

/** 角色说明：写死在页面里（与各角色页面的实际权限一致） */
const roleRows = [
  {
    key: 'dev',
    role: '开发',
    see: '源码、修复证据、缺口责任区、候选版本',
    write: '修复说明 / 修复证据 / 新候选版本（换版本才能复验）',
    ban: '改验收结论、关闭缺口、审批豁免、签字',
  },
  {
    key: 'wb',
    role: '白盒',
    see: '技术类缺口、接口 / 运行探测 / 交付物审计结果',
    write: '技术类缺口事实与证据（必须绑定候选版本 + 哈希）',
    ban: '写判定结论、签字、审批豁免、给自己派单',
  },
  {
    key: 'bb',
    role: '黑盒',
    see: '功能类缺口、任务执行结果（不读实现）',
    write: '功能类缺口事实与证据、任务判定（通过 / 卡住）',
    ban: '读源码与实现细节、写技术结论、签字',
  },
  {
    key: 'qs',
    role: '验收方',
    see: '全部缺口、证据包、豁免、门禁、审计日志',
    write: '签字、豁免审批、争议裁决、门禁结论、导出验收包',
    ban: '替开发改代码、伪造或删除证据、删除审计记录',
  },
  {
    key: 'admin',
    role: '管理员',
    see: '全部视图，另含用户、邀请码、角色预览、设置',
    write: '验收方的全部写权限 + 账号与角色管理',
    ban: '绕过门禁签字、删除审计、把预览当真实身份',
  },
  {
    key: 'client',
    role: '甲方（只读）',
    see: '进度、验收包、整改单、一页纸报告（只读）',
    write: '无：仅可查看 / 下载 / 打印',
    ban: '修改任何记录、审批豁免、代签内部结论',
  },
]

function roleRowClass({ row }) {
  return row.key === role.value ? 'cur-row' : ''
}
</script>

<style scoped>
.chips {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
  margin-top: 10px;
}
.chip {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 2px 10px;
  border: 1px solid var(--ah-border);
  border-radius: 999px;
  background: #f8fafc;
  font-size: 12px;
  white-space: nowrap;
}
.chip-num {
  color: var(--ah-primary);
  font-size: 13px;
}
.chip-zero {
  color: var(--ah-text-3);
  font-weight: 500;
}
.t {
  font-size: 13px;
  line-height: 1.45;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.n {
  font-size: 11.5px;
  line-height: 1.4;
  margin-top: 2px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
/* 表格内的标记：不依赖组件库标签在单元格里的宽度/配色表现，显式配色 */
.pill {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 26px;
  height: 20px;
  padding: 0 6px;
  border: 1px solid transparent;
  border-radius: 4px;
  font-size: 12px;
  font-weight: 500;
  line-height: 1;
  white-space: nowrap;
}
.pill-danger { color: #b91c1c; background: #fee2e2; border-color: #fca5a5; }
.pill-warning { color: #b45309; background: #fef3c7; border-color: #fcd34d; }
.pill-success { color: #15803d; background: #dcfce7; border-color: #86efac; }
.pill-info { color: #4b5563; background: #f3f4f6; border-color: #d1d5db; }
.pill-primary { color: #1d4ed8; background: #eef4ff; border-color: #c7d7fe; }
:deep(.cur-row) td {
  background: var(--ah-primary-weak) !important;
}
</style>
