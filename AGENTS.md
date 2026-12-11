# AGENTS.md — 项目强制基线（开发/测试 AI 必读）

> **开工前先读**：本目录下的 `交接说明.md`（位置、门禁、硬规则、常见任务）。


本文件优先于个人习惯和临时提示。任何开发、修复、测试、打包、交接任务开始前，必须先读：

1. `docs/企业级开发标准_模版_V1.0.0.md`（当前 v1.0.0，2026-12-07，含功能/UI设计、技术契约、测试验收、发布运维）
2. `docs/企业项目验收工作簿_模版_V1.0.0.xlsx`（含 `01_功能与UI完整性`、`02_技术基线`、`03_验收与追溯`、`04_测试与缺陷`、`05_发布门禁`、`06_交付物`）

## 每次任务必须做的事

- 在回复/提交说明中引用对应标准条款号（如 §2 功能UI/§5 测试验收）或工作簿验收点 ID；
- 涉及功能/缺陷/UI 时，先在工作簿 `01`/`02`/`03`/`04`/`05`/`06` 登记或更新状态；
- 任何“通过/已修复”必须附可复核证据（响应、日志、截图、时间、用例 ID）；
- 修改标准或工作簿后，更新工作簿日期和工作表状态；两份文件本身就是基线。
- 交接/发布前运行：

```bash
python scripts/check-standards-baseline.py
python scripts/check-media-matrix.py --report <cases.json> --backend-sha <候选SHA>
```

## 硬禁止

- 禁止删除/重建/清空生产数据库；
- 禁止用旧 SHA 的报告冒充当前版本；
- 禁止用 JPEG 种子图代替真实媒体矩阵；
- 禁止只验证“页面打开/接口 200”就判 UI/功能通过；
- 禁止把 BDUSS/bdstoken/Cookie 明文写入日志、报告、截图。

## 当前状态（AcceptanceHub）

- 候选版本：`0.1.0`（未交接）
- 阻塞项：填写到工作簿 04/05 表
- MED-01..12 未全绿前禁止交黑盒/白盒

## 新项目复用（只复制两份）

新产品/新项目只复制：

```text
docs/企业级开发标准_模版_V1.0.0.md
docs/企业项目验收工作簿_模版_V1.0.0.xlsx
```

然后：

1. 在新项目根目录放本 `AGENTS.md`（按项目改“当前状态”）；
2. 复制 `scripts/check-standards-baseline.py`、`scripts/check-media-matrix.py`；
3. 复制 `.githooks/pre-commit` 并执行 `git config core.hooksPath .githooks`；
4. 运行 `python scripts/check-standards-baseline.py` 确认基线可读；
5. 工作簿改名后更新 00 表项目名/版本/日期，保留 01/02/03/04/05/06 表。

`AGENTS.md`、检查脚本、hook 是工具，不是交付物；最终交付永远只有两份文件。




## 硬禁止（2026-12-08 追加）

- **禁止在源码、脚本、配置、文档中写盘符绝对路径**（如 `C:` / `D:` 开头的路径）。
  一律使用相对路径，或基于 `__file__` / `$PSScriptRoot` / `import.meta.url` 推导；
  外部工具路径（浏览器、VC、数据源）走**环境变量**。
- 门禁：`python scripts/check-relative-paths.py` 必须 PASSED；失败即阻断提交与交付。
- 例外仅限“历史记录类文档”（测试报告、安装记录），须在 `docs/path-allowlist.txt` 按
  `文件相对路径|片段` 登记，禁止用于可执行代码。

## 硬禁止（2026-12-11 追加：版本控制，标准 §14）

- **项目初始化第一步必须 `git init`**，并立刻提交一份基线；没有本地仓库不得开始写业务代码。
- **每个可验证的修改都要提交一次**；禁止把多天工作压成一次提交，也禁止"没提交就打包交付"。
- **每次交付必须打 tag**：`release-<BUILD_ID>`，且 tag 指向构建所用提交。
- **禁止提交**：密钥/令牌、`*.db`、`node_modules/`、构建产物（`server/build/`、`web/dist/`）。
- 门禁：`python scripts/check-vcs-baseline.py` 必须 PASSED；`pack-all.ps1` 在脏工作区直接拒绝出包。
- 回退要求：任意 `release-*` tag 可 checkout 并重新构建启动（health 200）。

## 硬禁止（2026-12-11 追加：证据先行，标准 §15）

- **没有证据不许改代码**：改之前先用 `python scripts/probe.py` 复现并留下 JSONL 记录，
  写一份修复单（`scripts/fix-record.py --template FIX-xxx > artifacts/fixes/FIX-xxx.json`）。
- **禁止臆测用词**：结论里不得出现「可能/看起来/应该/估计」；只能写证据里的实际字段。
- **未验证必须标注**：只有代码阅读没有实跑的，标 `未验证`；环境不具备的标 `无法验证`。
- **复验必须对照**：改完用同一条探针命令再跑一次，与改前记录并列。
- 门禁：`python scripts/fix-record.py --check artifacts/fixes/*.json` 与
  `python scripts/check-evidence.py --findings <报告>` 必须 PASSED。
