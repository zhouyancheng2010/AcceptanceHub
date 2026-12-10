<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>门禁</b>
        <span class="sub">四类：设计 / 质量 / 交付 / 上线。任一项不达标不得放行</span>
        <span class="right">
          <el-tag size="small" type="danger" effect="dark">当前：不可放行</el-tag>
        </span>
      </div>
      <el-table :data="gates" size="small">
        <el-table-column prop="id" label="门禁" width="90" />
        <el-table-column prop="stage" label="阶段" width="90" />
        <el-table-column prop="item" label="检查项" min-width="240" />
        <el-table-column prop="judge" label="判据" min-width="220" show-overflow-tooltip />
        <el-table-column label="结论" width="100">
          <template #default="{ row }">
            <el-tag size="small" :type="row.result === '达标' ? 'success' : row.result === '未执行' ? 'info' : 'danger'" :effect="row.result === '未达标' ? 'dark' : 'plain'">
              {{ row.result }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="owner" label="负责人" width="80" />
        <el-table-column prop="date" label="日期" width="110" />
        <el-table-column prop="note" label="说明" min-width="200" show-overflow-tooltip />
      </el-table>
    </div>

    <div class="grid g2" style="margin-top: 12px">
      <div class="card">
        <div class="card-h"><b>验收计划</b><span class="sub">验什么 + <b style="color: var(--ah-warn)">不验什么</b></span></div>
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item label="验收范围">账号 / 背词 / 听写 / 练习 / 导入导出 / 设置</el-descriptions-item>
          <el-descriptions-item label="不验范围">
            <el-tag size="small" type="warning" effect="plain" style="margin-right: 6px">移动端（本期不做）</el-tag>
            <el-tag size="small" type="warning" effect="plain">国际化（客户确认不需要）</el-tag>
          </el-descriptions-item>
          <el-descriptions-item label="参与角色">开发（我）· 白盒AI · 黑盒AI · 验收方（我）</el-descriptions-item>
          <el-descriptions-item label="时间窗">2026-12-07 ~ 2026-12-10</el-descriptions-item>
        </el-descriptions>
        <div class="hint" style="margin-top: 8px">
          计划阶段必须先登记「不验范围 + 理由」，否则不得进入实现阶段。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>交付生命周期</b><span class="sub">每步都有准出条件</span></div>
        <el-steps direction="vertical" :active="6" style="height: 300px">
          <el-step title="计划" description="范围与不验范围已登记" />
          <el-step title="实现 / 测试" description="候选版本冻结（SHA）" />
          <el-step title="体检" description="缺口全部有责任人与期限" />
          <el-step title="修复 / 复检" description="换版本 + 同判据重跑" />
          <el-step title="门禁评估" description="P0=0 · 证据完整 · 交付物齐套" />
          <el-step title="评审 → 签字" description="证据包快照 + 人签字" />
          <el-step title="交付 / 观察期" description="接收确认 + 遗留项登记" />
        </el-steps>
      </div>
    </div>
  </div>
</template>

<script setup>
import { gates } from '@/data/mock'
</script>
