<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>术语与编码对照</b>
        <span class="sub">内部编码可追溯，甲方视图默认中文优先</span>
        <span class="right row" style="gap: 8px">
          <span class="hint">显示技术编码</span>
          <el-switch v-model="app.showCodes" size="small" />
        </span>
      </div>

      <div class="gl-callout">
        内部编码（F-0001 / BSL-021 / CAP-UX-002）是给系统追溯用的，不是给甲方看的。
        本页把两套说法并排放：甲方问「这是什么」时，先给中文解释，再给编码与出处。
      </div>
      <div class="hint" style="margin-top: 8px">
        「显示技术编码」开关<b>对所有页面生效</b>：关闭时列表、筛选、报告中的内部编号默认隐藏；
        本页对照表除外——否则就没有地方解释编码了。甲方现场要求看编码时，再打开开关逐条指给他看。
      </div>
    </div>

    <div class="card">
      <div class="card-h">
        <b>业务术语表</b>
        <span class="sub">先把甲方的话翻译成系统里的对象，再谈结论</span>
        <span class="right"><el-tag size="small" type="info" effect="plain">9 个高频词</el-tag></span>
      </div>
      <el-table :data="terms" size="small">
        <el-table-column label="术语" width="150">
          <template #default="{ row }"><b>{{ row.term }}</b></template>
        </el-table-column>
        <el-table-column prop="desc" label="一句话解释" min-width="360" />
        <el-table-column label="甲方会怎么问" min-width="300">
          <template #default="{ row }"><span class="hint">“{{ row.ask }}”</span></template>
        </el-table-column>
      </el-table>
      <div class="hint" style="margin-top: 8px">
        回答口径：先讲中文结论与影响，再补编码作为“可追溯的凭证”；不要一上来报编号。
      </div>
    </div>

    <div class="card">
      <div class="card-h">
        <b>编码对照表</b>
        <span class="sub">编码 → 类型 → 中文名 → 出处</span>
        <span class="right"><el-tag size="small" type="warning" effect="plain">内部编码 · 演示值</el-tag></span>
      </div>
      <el-table :data="codes" size="small">
        <el-table-column label="编码" width="140">
          <template #default="{ row }"><span class="mono">{{ row.code }}</span></template>
        </el-table-column>
        <el-table-column prop="type" label="类型" width="110">
          <template #default="{ row }">
            <el-tag size="small" :type="row.tag" effect="plain">{{ row.type }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="cn" label="中文名" width="220" />
        <el-table-column prop="from" label="出处" min-width="280" />
      </el-table>
      <div class="hint" style="margin-top: 8px">
        命名规则：<span class="mono">F</span> 缺口（Finding）·
        <span class="mono">BSL</span> 基线条款（Baseline）·
        <span class="mono">CAP</span> 能力项（Capability）·
        <span class="mono">GATE</span> 门禁 ·
        <span class="mono">W</span> 豁免（Waiver）·
        <span class="mono">EV</span> 证据 ·
        <span class="mono">C</span> 候选版本 ·
        <span class="mono">S</span> 签字快照。
        编号只在系统内唯一，不跨项目复用。
      </div>
    </div>
  </div>
</template>

<script setup>
import { app } from '@/stores/app'

const terms = [
  {
    term: '能力矩阵',
    desc: '把“系统该有的能力”按账号、交互、通知、运维等域列成一张表，逐项给证据等级；先定查什么，再谈查得怎么样。',
    ask: '你们到底测了哪些？没测的算不算通过？',
  },
  {
    term: '证据等级 L0–L4',
    desc: 'L0 无证据 / L1 仅声明 / L2 截图或日志 / L3 可重复用例 / L4 自动化 + 哈希；等级越高越能复核，L0 一律不算通过。',
    ask: '这条结论凭什么？我自己能复现吗？',
  },
  {
    term: '缺口',
    desc: '有判据、有证据、可复现的不符合项；不是“优化建议”，关掉它需要修复证据或正式豁免。',
    ask: '这算缺陷还是你们要求太高？谁来定？',
  },
  {
    term: '豁免',
    desc: '暂时不修，但必须写清理由、风险、责任人与到期日；到期未复审会自动恢复阻断，不能悄悄延期。',
    ask: '不修能不能先上线？出了事谁负责？',
  },
  {
    term: '候选版本',
    desc: '冻结后不可变的被测版本，带 SHA 与构建时间；换了版本，旧证据作废，必须重新复验。',
    ask: '你测的是我手里这个版本吗？',
  },
  {
    term: '门禁',
    desc: '阶段放行条件（如 P0 清零、证据完整率 ≥ 95%、交付物齐套）；不达标就不放行，不能靠口头承诺绕过。',
    ask: '凭什么说现在还不能验收？',
  },
  {
    term: '快照',
    desc: '签字那一刻的版本、标准、证据哈希的不可变记录；事后改证据会对不上快照。',
    ask: '签完字以后证据被改了怎么办？',
  },
  {
    term: '派单',
    desc: '系统按覆盖清单把检查任务分给白盒、黑盒、开发；AI 不能自选题目，防止“只查自己会的”。',
    ask: '是不是只挑你们会的测？',
  },
  {
    term: '承诺核验',
    desc: '把甲方口头或邮件里的承诺转成可核验条目，逐条要证据；没证据的承诺按“未实现”记录。',
    ask: '当时说好的这个功能呢？',
  },
]

const codes = [
  { code: 'F-0001', type: '缺口', tag: 'danger', cn: '缺口编号（Finding）', from: '缺口账本 · 例：F-0004 消息中心缺失' },
  { code: 'BSL-011', type: '条款', tag: 'warning', cn: '基线条款（Baseline）', from: '标准包 PACK-CORP-1.0.0 / 基线检查集' },
  { code: 'CAP-UX-002', type: '能力', tag: 'success', cn: '能力项（Capability）', from: '能力矩阵 · 对应条款 MATRIX-UX-002' },
  { code: 'GATE-02', type: '门禁', tag: 'info', cn: '门禁项（P0 缺口清零）', from: '门禁与验收计划 · G3 质量' },
  { code: 'W-0001', type: '豁免', tag: 'warning', cn: '豁免单（Waiver）', from: '豁免管理 · 关联缺口 F-0010' },
  { code: 'EV-0401', type: '证据', tag: 'success', cn: '证据条目（Evidence）', from: '三方提交 / 证据包 · 越权用例 12 条' },
  { code: 'C-ENG-101', type: '候选', tag: 'info', cn: '候选版本（1.0.1）', from: '项目与候选版本 · 冻结于 15:20' },
  { code: 'S-0001', type: '签字', tag: 'danger', cn: '签字快照（Signature）', from: '签字与快照 · 1.0.0 单人模式' },
]
</script>

<style scoped>
.gl-callout {
  background: var(--ah-primary-weak);
  border: 1px solid #dbe6ff;
  border-radius: 8px;
  padding: 10px 12px;
  color: #1e3a8a;
  font-size: 12.5px;
  line-height: 1.8;
}
</style>
