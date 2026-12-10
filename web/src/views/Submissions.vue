<template>
  <div>
    <div class="card">
      <div class="card-h">
        <b>三方提交</b>
        <span class="sub">白盒/黑盒填资料填证据 → 开发读取 → 修复 → 复验</span>
        <span class="right"><el-tag size="small" type="info" effect="plain">幂等键 + 422 修正建议</el-tag></span>
      </div>

      <el-table :data="submissions" size="small">
        <el-table-column prop="id" label="提交ID" width="100" />
        <el-table-column label="角色" width="100">
          <template #default="{ row }">
            <el-tag size="small" effect="plain">{{ row.role }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="kind" label="类型" width="100" />
        <el-table-column prop="target" label="目标" width="150" />
        <el-table-column label="结果" width="90">
          <template #default="{ row }">
            <el-tag size="small" :type="row.result === '受理' ? 'success' : 'danger'" :effect="row.result === '受理' ? 'plain' : 'dark'">
              {{ row.code }} {{ row.result }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column prop="note" label="说明" min-width="240" show-overflow-tooltip />
        <el-table-column prop="at" label="时间" width="140" />
      </el-table>
    </div>

    <div class="grid g2" style="margin-top: 12px; grid-template-columns: 1.1fr 1fr">
      <div class="card">
        <div class="card-h"><b>422 可执行修正建议（示例）</b><span class="sub">SUB-0104</span></div>
        <pre class="mono" style="background: #f8fafc; border: 1px solid var(--ah-border); border-radius: 8px; padding: 12px; margin: 0; overflow: auto; line-height: 1.7">{
  "code": "ACC-422-013",
  "message": "证据缺少候选版本绑定",
  "fixes": [
    { "field": "evidence[0].candidate",
      "expected": "a91f4c2e…7b9d",
      "actual": "空",
      "hint": "先 GET /candidates?project=ENG 取冻结版本" },
    { "field": "evidence[0].sha256",
      "expected": "64 位小写 hex",
      "hint": "accepthub hash 文件路径" }
  ],
  "doc": "条款 AUTH-003 / 标准 §9.3"
}</pre>
        <div class="hint" style="margin-top: 8px">
          给 AI 的错误必须是「怎么改」，不是「错了」——否则它会重试同样的错误。
        </div>
      </div>

      <div class="card">
        <div class="card-h"><b>权限红线</b><span class="sub">一条记录三段授权</span></div>
        <el-table :data="segments" size="small">
          <el-table-column prop="seg" label="区段" width="90" />
          <el-table-column prop="fields" label="字段" min-width="180" />
          <el-table-column prop="who" label="可写角色" width="120" />
        </el-table>
        <el-alert type="error" :closable="false" show-icon style="margin-top: 10px"
          title="开发对测试证据只读；不可写结论、不可改证据、不可关闭记录（否则 403，如 SUB-0105）。" />
      </div>
    </div>

    <div class="card">
      <div class="card-h"><b>提交协议</b><span class="sub">Web / HTTP / CLI 三入口同一套 schema</span></div>
      <pre class="mono" style="background: #f8fafc; border: 1px solid var(--ah-border); border-radius: 8px; padding: 12px; margin: 0; line-height: 1.8">POST /api/projects/ENG/candidates/a91f4c2e/submissions
Authorization: Bearer &lt;agent-token&gt;      # 令牌自带 project + role
Idempotency-Key: &lt;内容哈希&gt;               # 幂等，防重复刷

accepthub submit --role wb --file evidence.json
accepthub pull   --role dev --status open  --out .accepthub/</pre>
      <div class="hint" style="margin-top: 8px">
        四条硬规则：幂等 · 必填即校验 · 批量逐条返回 · 三入口口径一致。
      </div>
    </div>
  </div>
</template>

<script setup>
import { submissions } from '@/data/mock'

const segments = [
  { seg: '事实区', fields: '标题 / 复现 / 期望 / 实际 / 证据ID', who: '白盒 · 黑盒' },
  { seg: '责任区', fields: '修复说明 / 修复证据 / 修复版本', who: '开发' },
  { seg: '裁决区', fields: '严重度终值 / 结论 / 豁免 / 争议裁定', who: '验收方' },
]
</script>
