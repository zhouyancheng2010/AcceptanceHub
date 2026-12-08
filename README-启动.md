# AcceptanceHub 启动说明

这是「验收系统 + 标准条款库」的新工作区，由 `EngRise/project-baseline` 初始化而来。

## 现在已有什么

| 内容 | 位置 |
|---|---|
| 强制基线规则 | `AGENTS.md` |
| 开发标准 v1.0.0 | `docs/企业级开发标准_V1.0.0.md` |
| 验收工作簿（7 表，含示例数据） | `docs/企业项目验收工作簿_AcceptanceHub_V0.1.0.xlsx` |
| 门禁脚本 | `scripts/check-*.py`、`gen-sha256.ps1` |
| 提交钩子 | `.githooks/pre-commit` |
| 需求评估（条款库） | `docs/标准数字化需求评估_V1.0.md` |
| 交付标准参考（上一个项目怎么收的） | `docs/结项清单_EngRise_V1.0.0.md` |

门禁已通过：STANDARDS PASSED / MEDIA 12-12 / TRACEABILITY 0 异常。

## 本次要做的产品

**验收系统（AcceptanceHub）**：把"AI 提交事实 + 系统校验 + 人签字"做成闭环。

核心范围（Demo）：
1. 记录模型：验收点 / 缺陷 / 测试执行 / 门禁 / 交付物
2. 三个 agent 脚本（开发 / 白盒 / 黑盒）通过 API 提交结构化记录
3. 校验复用：`check-standards-baseline` / `check-traceability` / `check-media-matrix` 的规则
4. 状态机：`claimed → verified → signed`（AI 只能到 claimed）
5. 证据哈希：每条记录必须引用证据文件 + SHA256
6. 导出 xlsx：必须与现有 7 表工作簿**结构一致**
7. 极简看板：验收点通过率 / 门禁红绿灯 / MED 矩阵 / 结构校验结果

## 技术约束

- 不新建第二套标准或工作簿结构，直接复用 `project-baseline/`
- 数据库先 SQLite（后续可换 PG），API 用 FastAPI
- 前端复用 EngRise 的设计语言（Element Plus，白底、蓝色主色 #2563EB）
- 不允许 AI 自称"通过"；没有证据哈希的记录一律 `rejected`

## 第一步

先出**一页设计方案**（表结构 + API 列表 + 状态机 + 与 7 表工作簿的字段映射），确认后再写代码。
