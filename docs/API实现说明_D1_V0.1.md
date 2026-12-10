# D1 业务 API 实现说明（工单 / 交接单 / 测试资料 / 证据 / 复核）V0.1

> 对应契约：`docs/API契约_D1_V0.1.md` §3–§7、§9、§10。
> 对应审计规范：`docs/审计链canonical规范_V0.1.md`（以 `scripts/verify-audit.py` 为参考实现）。
> 交付文件：`server/store.{h,cpp}`、`server/api_orders.{h,cpp}`、`server/api_intake.{h,cpp}`、
> `server/api_evidence.{h,cpp}`、`server/api_review.{h,cpp}`。
> 未修改：`server/main.cpp`、`server/auth.*`、`server/db.*`、`server/CMakeLists.txt`、
> `web/`、`db/001..003`、`docs/API契约_D1_V0.1.md`。`db/004_workflow.sql` 由骨架创建，本实现未改。

---

## 一、接入方式（需要合并的代码）

### 1. `server/main.cpp`

在 `#include "util.h"` 之后增加 4 个 include：

```cpp
#include "api_orders.h"
#include "api_intake.h"
#include "api_evidence.h"
#include "api_review.h"
```

在 `svr.Post("/api/v1/auth/logout", handle_logout);` 之后、`svr.Options(...)` 之前增加 4 行：

```cpp
  mount_orders(svr);    // 工单 + 交接单
  mount_intake(svr);    // cases / envs / runs
  mount_evidence(svr);  // 证据上传/下载/复算
  mount_review(svr);    // 复核
```

说明：

- `mount_evidence` 会把 `payload_max_length` 调到 112MB（100MB 文件 + multipart 余量），
  覆盖 main 里先设置的 8MB；业务层再精确拒收 >100MB。
- 4 个挂载函数都只接收 `httplib::Server&`，不依赖 main 内部函数/静态变量。

### 2. `server/CMakeLists.txt`

把以下 5 个源文件加入 `add_executable(accepthub-server ...)`：

```cmake
  store.cpp
  api_orders.cpp
  api_intake.cpp
  api_evidence.cpp
  api_review.cpp
```

不需要新增 include 目录：`server/` 下源文件用 `"auth.h"` / `"third_party/httplib.h"` 相对包含，
CMake 已有 `third_party` include 目录；C++17 已开启。

---

## 二、端点实现要点（一句一条）

### 工单

| 端点 | 实现要点 |
|---|---|
| `GET /api/v1/orders` | 游标分页（`base64(created_at|id)`，`ORDER BY created_at DESC,id DESC`，禁止 offset），支持 `project/project_id`、`assignee`、`status`、`cursor`、`limit` 过滤；`project` 不在 token 范围 → 404。 |
| `GET /api/v1/orders/{id}` | 按 `id + project_id IN (token.projects)` 取详情，返回工单字段 + `events` + 派生的 `submits` / `verifies` 时间线；越权按 404。 |
| `POST /api/v1/orders` | 仅 `qs/admin`；服务端生成/校验 ID，校验 severity/assignee_role/数组字段；写 `order.created` 审计。 |
| `POST /api/v1/orders/{id}/ack` | 仅 `open→acked`，服务端用登录用户写 `ack_by/ack_at`，忽略客户端伪造的 `by`；写 `order_event(seq)` + `order.acked` 审计。 |
| `POST /api/v1/orders/{id}/submit` | 仅 `acked→submitted`；`before/after/command/evidence_sha` 缺一 → 422 并逐项 fixes；sha 必须 64 hex 且能在 `evidence` 表查到、且同项目；写事件 + `order.submitted` 审计。 |
| `POST /api/v1/orders/{id}/verify` | 仅 `qs/admin`，仅 `submitted→verified/rejected`；`result` 只收 `verified/rejected`；写事件 + `order.verified/order.rejected` 审计。 |
| `POST /api/v1/orders/{id}/reopen` | 仅 `qs/admin`，仅 `rejected→open`；清空 `ack_by/ack_at` 以便重新承接；写 `order.reopened` 审计。 |

### 交接单

| 端点 | 实现要点 |
|---|---|
| `GET /api/v1/handovers` | 按项目边界 + `(at,id)` 游标分页，返回 `to` 数组与 `ack_*`。 |
| `POST /api/v1/handovers` | 仅 `dev/admin`；`candidate` 必须属于该项目；`sha` 64 hex；`to` 非空数组；`artifacts/env` 非空；服务端生成 `HO-...`。 |
| `POST /api/v1/handovers/{id}/ack` | 仅 `wb/bb/admin`（黑盒/白盒确认接收）；重复 ack → 409；服务端写 `ack_by/ack_at`。 |

### 测试资料

| 端点 | 实现要点 |
|---|---|
| `GET /api/v1/cases` | 项目边界 + `target` 过滤 + `(at,id)` 游标分页，返回 `steps/expect` 原文本。 |
| `POST /api/v1/cases` | 非 client；`name/target` 必填；`candidate` 若给必须属于本项目；ID 可客户端给或服务端生成；重复 ID → 409。 |
| `POST /api/v1/cases/import` | 支持裸数组或 `{items:[...]}/{cases:[...]}`；≤1000 条，否则 413；整批预校验 + 单事务，重复 ID 回滚 409。 |
| `GET /api/v1/envs` | 项目边界 + `(at,id)` 游标分页。 |
| `POST /api/v1/envs` | 非 client；`name` 必填；服务端生成 `ENV-...`；`os/browser/build/account` 保存原文。 |
| `GET /api/v1/runs` | 项目边界 + `candidate` 过滤 + `(at,id)` 游标分页，`case_ids/evidence_ids` 解析为数组返回。 |
| `POST /api/v1/runs` | 非 client；校验 `passed+failed+blocked == len(case_ids)`、`evidence_ids` 非空、case/evidence 均存在且同项目、case_ids 不重复；executor 为空时用登录用户；服务端生成 `RUN-...`。 |

### 证据

| 端点 | 实现要点 |
|---|---|
| `POST /api/v1/evidence/upload` | multipart 必填 `project`、`file`，可选 `candidate/target/sha256`；服务端复算 SHA256 与声明比对（不一致 422）；0 字节 422；>100MB 413；扩展名白名单；内容寻址写 `data/blobs/<前2位>/<sha256>`；同项目同 sha 幂等返回已有记录（`stored:false`）。 |
| `GET /api/v1/evidence/{id}` | 项目边界取元数据；额外返回 `target`（从上传审计事件回读）、`blob_exists/blob_size`。 |
| `GET /api/v1/evidence/{id}/content` | 项目边界后读 blob 返回原文，带 `Content-Disposition`、`X-Evidence-Sha256`、`Cache-Control: private`。 |
| `GET /api/v1/evidence/{id}/verify` | 项目边界后重算磁盘 blob 的 SHA256，返回 `match/computed_sha256/size/stored_size`；blob 缺失 → 404。 |

### 复核

| 端点 | 实现要点 |
|---|---|
| `GET /api/v1/reviews` | 项目边界 + `subject` 过滤 + `(at,id)` 游标分页。 |
| `POST /api/v1/reviews` | 非 client；`reviewer != author`（422）；`evidence` 必须命中原生正则的哈希/命令/数字之一（422）；`verdict` ∈ {一致,不一致,无法判定}；写 `review.created` 审计。 |

### 通用错误体

所有错误统一：

```json
{"ok":false,"error":"人类可读","code":"ACC-xxx-yyy","fixes":["下一步"]}
```

本实现使用的错误码：

| code | HTTP | 场景 |
|---|---|---|
| ACC-400-001 | 400 | JSON 非法 / 缺 Content-Type / cursor 非法 / 参数类型错 |
| ACC-401-001 | 401 | Bearer 缺失/无效（骨架 auth 返回） |
| ACC-403-001 | 403 | 角色不允许（verify/reopen 非 qs/admin、client 写、交接单角色） |
| ACC-404-001 | 404 | 对象不存在或跨项目（项目边界统一 404） |
| ACC-409-001 | 409 | 状态机非法转移 / 重复 ID / 重复 ack |
| ACC-409-002 | 409 | 相同 sha 跨项目/跨候选复用冲突（001 全局 UNIQUE 限制） |
| ACC-413-001 | 413 | >100MB 证据 / 单批导入 >1000 |
| ACC-422-001 | 422 | 字段缺失/非法、状态字段非法、统计不齐 |
| ACC-422-002 | 422 | evidence_sha / 声明 sha 非 64hex、与证据库不符、与复算不一致 |
| ACC-422-003 | 422 | runs.evidence_ids 含未知/跨项目证据 |
| ACC-422-004 | 422 | 0 字节 / 扩展名不在白名单 |
| ACC-500-001 | 500 | DB/IO 内部错误 |

`ACC-409-002`、`ACC-422-004` 是契约为覆盖具体场景的扩展码（仍符合 `ACC-xxx-yyy`），已在本文登记。

---

## 三、状态机与权限（服务端强制）

```text
工单：open ──ack──▶ acked ──submit──▶ submitted ──verify(result=verified)──▶ verified
                                              └──verify(result=rejected)──▶ rejected
rejected ──reopen──▶ open
```

- 非法转移一律 409，并在 `fixes` 给出「当前 status + 应先调用哪个端点」。
- 状态检查在事务内再次复核（`SELECT status` + `UPDATE ... WHERE status=...` + `sqlite3_changes==1`），
  防检查后状态被并发修改。
- `verify/reopen` 仅 `qs/admin`；`dev/bb/wb` 调 verify → 403（先判角色，再判状态）。
- `client` 全部只读（写接口 403）；`admin/qs` 按骨架 `auth::in_project` 语义覆盖全部项目。

---

## 四、跨项目边界

- 所有列表/详情/写操作 SQL 都带 `project_id IN (token.projects)`；
  指定了不在 token 范围的项目 → **404**（不是 403），避免项目探测。
- 骨架 `auth::in_project` 的 D1 语义是：`admin/qs` 全项目；`projects` 为空表示尚未开通项目授权（放行）。
  为保持 SQL 仍能收口，`actor_from()` 在「admin/qs 或 projects 为空」时从 `project` 表加载全部项目 ID。
- **风险**：空 `project_ids` 的 token 会被视为全项目放行（继承骨架语义）。正式环境应给每个 token 落
  `project_ids_json`；本实现未擅自收紧，否则会与骨架 `auth::in_project` 行为不一致。

---

## 五、游标分页

```text
cursor = base64(last_created_at + "|" + last_id)
查询：... AND (created_at < :t OR (created_at = :t AND id < :id))
      ORDER BY created_at DESC, id DESC LIMIT :limit+1
```

- 第二页不重复：首次多取 1 条判断 `has_more`，只返回 `limit` 条；`next_cursor` 用最后一条的 `(created_at,id)`。
- `limit` 默认 50，上限 200；非法/非数字按 50。
- 工单用 `created_at`，其余资源用 `at`；所有游标都禁止 offset。
- `next_cursor` 为空字符串表示没有下一页。

---

## 六、证据存储与校验

### 落盘

```text
$AH_DATA_DIR（未设置时相对仓库根 data/）
  └─ blobs/
       └─ <sha256 前 2 位>/
            └─ <sha256>          # 内容寻址，扩展名不参与路径
```

- 上传时先复算 SHA256，再写临时文件并 rename；同路径同大小已存在则复用。
- 0 字节 → 422；>100MB → 413（分片/流式留 D2）。
- 扩展名白名单：png/jpg/jpeg/gif/webp/bmp/svg/pdf/txt/log/json/jsonl/csv/md/html/htm/xml/yaml/yml/zip/gz/tar/7z/mp4/webm/mp3/wav/har/sql/doc/docx/xls/xlsx/ppt/pptx/rtf/toml/ini/cfg/patch/diff/trace/pcap。
- MIME 优先客户端 `content_type`，为空或 octet-stream 时按扩展名推断。

### 幂等 / 冲突

- `evidence.sha256` 在 001 中是全局 UNIQUE：
  - 同项目同 sha → 返回已有 `evidence_id`，`stored:false`、`idempotent:true`；
  - 同 sha 不同项目 → 409 `ACC-409-002`（拒绝跨项目复用，避免泄露）；
  - 同 sha 不同候选 → 409 `ACC-409-002`（防错误绑定；D2 若需同文件多候选，需改 001 约束或加引用表）。
- 上传并发撞 UNIQUE 时回查已有记录并返回（幂等），不报 500。
- `target` 在 001 的 evidence 表没有列，本实现写入 `audit_event.detail.payload.target`；
  `GET /evidence/{id}` 通过审计链回读该字段（`action='evidence.uploaded' AND target=:id`）。

### 与工单 submit 的防伪造

`submit` 不信任客户端 sha：

1. 64 hex 格式校验；
2. `SELECT id, origin_project FROM evidence WHERE sha256=?` 必须查到；
3. `origin_project` 必须等于工单项目。

所以「不存在的 sha」不会进入状态 submitted，返回 422 `ACC-422-002`。

---

## 七、审计链（append-only）

每次写操作在同一 `BEGIN IMMEDIATE` 事务内：

1. `seq = SELECT COALESCE(MAX(seq),0)+1 FROM audit_event`；
2. `prev_hash = 上一行 hash`（首条 64 个 0）；
3. `hash = sha256(canonical)`，canonical 与 `scripts/verify-audit.py` 逐字节一致；
4. 插入 `audit_event(seq, prev_hash, hash, at, actor, role, action, target, detail, server_at)`；
5. 业务行 + `order_event` + 审计一起提交，失败整体回滚。

`detail` 内嵌：

```json
{"token_id":"TK-...","payload_hash":"sha256(payload)","payload":{...}}
```

原因：001 的 `audit_event` 没有 `token_id/payload_hash` 列；契约 §8 要求的这两个语义放在 `detail` 里，
不影响 canonical 复算（detail 作为字符串参与哈希）。

已实现事件：`order.created/acked/submitted/verified/rejected/reopened`、
`handover.created/acked`、`case.created/imported`、`env.created`、`run.created`、
`evidence.uploaded`、`review.created`。

---

## 八、SQL 查询清单与索引

> 以下索引来自 `db/004_workflow.sql`（骨架）与 `db/003_perf_index.sql`。
> 注意：骨架 `main.cpp` 当前 migrations 列表是 `001,002,004`，**未执行 003**；
> 若需要 `idx_evidence_proj_server` / `idx_audit_target_seq`，需把 003 加入 migrations 或手工执行。
> 本说明的测试库在压测前手工执行过 003，用于核对查询计划。

| 查询 | 典型 SQL | 使用的索引 |
|---|---|---|
| 工单列表（仅项目） | `WHERE project_id IN (...) ORDER BY created_at DESC,id DESC LIMIT n` | `idx_work_order_cursor(project_id,created_at,id)` |
| 工单列表（项目+状态+assignee） | `WHERE project_id IN (...) AND status=? AND assignee_role=? ORDER BY created_at DESC,id DESC` | `idx_work_order_queue(project_id,assignee_role,status,created_at,id)` |
| 工单详情 / 状态复核 | `WHERE id=? AND project_id IN (...)` | `work_order` 主键 + `idx_work_order_cursor` 的 project 前导 |
| 工单时间线 | `WHERE order_id=? ORDER BY seq ASC` | `idx_order_event_order(order_id,seq)` + `UNIQUE(order_id,seq)` |
| 交接单列表 | `WHERE project_id IN (...) ORDER BY at DESC,id DESC` | `idx_handover_cursor(project_id,at,id)` |
| 交接单按候选 | `WHERE candidate_id=?`（D2/审计） | `idx_handover_candidate(candidate_id,at)` |
| 用例列表 | `WHERE project_id IN (...) [AND target=?] ORDER BY at DESC,id DESC` | `idx_test_case_cursor(project_id,at,id)`；target 过滤用 `idx_test_case_target(project_id,target)` |
| 环境列表 | `WHERE project_id IN (...) ORDER BY at DESC,id DESC` | `idx_test_env_cursor(project_id,at,id)` |
| 执行列表 | `WHERE project_id IN (...) [AND candidate_id=?] ORDER BY at DESC,id DESC` | `idx_test_run_cursor(project_id,at,id)`；候选过滤 `idx_test_run_candidate(candidate_id,at)` |
| 复核列表 | `WHERE project_id IN (...) [AND subject=?] ORDER BY at DESC,id DESC` | `idx_review_cursor(project_id,at,id)`；subject 过滤 `idx_review_subject(subject,at,id)` |
| 证据详情 | `WHERE id=? AND origin_project IN (...)` | `evidence` 主键 + `idx_evidence_proj_server`（003） |
| submit 防伪造 / 幂等 | `WHERE sha256=?` | `evidence.sha256 UNIQUE` 自动索引 |
| 证据 target 回读 | `WHERE action='evidence.uploaded' AND target=? ORDER BY seq DESC LIMIT 1` | `idx_audit_target_seq(target,seq)`（003）；没有 003 时走 `idx_audit_action(action,at)` + 排序 |
| 审计追加取号 | `SELECT COALESCE(MAX(seq),0)+1 FROM audit_event` | `audit_event` 主键 `seq` |
| 审计取前驱 | `ORDER BY seq DESC LIMIT 1` | 主键 `seq` |
| 候选校验 | `WHERE id=? AND project_id=?` | `candidate` 主键 |
| 用户角色解析（assignee=用户 ID） | `WHERE id=?` | `app_user` 主键 |
| token 校验（骨架） | `WHERE token_hash=?` | `api_token.token_hash UNIQUE` |
| 全项目解析（admin/qs/空 projects） | `SELECT id FROM project ORDER BY id` | `project` 主键 |

实测查询计划（执行 003 后）：

```text
orders project+cursor          -> SEARCH work_order USING COVERING INDEX idx_work_order_cursor (project_id=?)
orders project+status+assignee -> SEARCH work_order USING COVERING INDEX idx_work_order_queue (project_id=? AND assignee_role=? AND status=?)
handover project+cursor        -> SEARCH handover USING COVERING INDEX idx_handover_cursor (project_id=?)
cases project+cursor           -> SEARCH test_case USING COVERING INDEX idx_test_case_cursor (project_id=?)
runs project+cursor            -> SEARCH test_run USING COVERING INDEX idx_test_run_cursor (project_id=?)
reviews subject                -> SEARCH review_record USING INDEX idx_review_subject (subject=?)
evidence project               -> SEARCH evidence USING COVERING INDEX idx_evidence_proj_server (origin_project=?)
audit target                   -> SEARCH audit_event USING INDEX idx_audit_action (action=?) + TEMP B-TREE（规划器选择）
```

> 审计 target 查询在数据量小/统计信息缺失时规划器会选 `idx_audit_action`；如强制走 target 索引，
> 可改为 `INDEXED BY idx_audit_target_seq`，但会牺牲 action 过滤的通用性，D1 保持规划器自选。

---

## 九、实测命令与输出（真实跑过）

### 9.1 测试环境

```text
测试库：artifacts/test2/accepthub.db（001 + 002 + 004，另手工执行 003 用于查询计划）
数据目录：artifacts/test2/data（`AH_DATA_DIR`）
服务：artifacts/test-build/accepthub-test.exe（骨架 main + 本实现 4 个 mount）
监听：127.0.0.1:18081
测试项目：ENG；候选：C-ENG-101；角色 token：tok-dev / tok-qs / tok-wb / tok-bb / tok-client
```

> 测试 token 只存在于测试库（`api_token.token_hash = sha256(token)`），不是生产账号。
> 构建产物与测试库在 `artifacts/`，不进入交付源码目录。

### 9.2 游标翻页（两页不重复）

```bash
curl -s -H "Authorization: Bearer tok-dev" \
  "http://127.0.0.1:18081/api/v1/orders?project=ENG&limit=2"
```

```json
{"ok":true,"data":{"items":[
 {"id":"WO-ENG-0003","status":"open","created_at":"2026-12-10T00:00:03.000Z", "...":"..."},
 {"id":"WO-ENG-0002","status":"open","created_at":"2026-12-10T00:00:02.000Z", "...":"..."}
],"next_cursor":"MjAyNi0xMi0xMFQwMDowMDowMi4wMDBafFdPLUVORy0wMDAy"}}
```

```bash
curl -s -G -H "Authorization: Bearer tok-dev" \
  --data-urlencode "project=ENG" --data-urlencode "limit=2" \
  --data-urlencode "cursor=MjAyNi0xMi0xMFQwMDowMDowMi4wMDBafFdPLUVORy0wMDAy" \
  "http://127.0.0.1:18081/api/v1/orders"
```

```json
{"ok":true,"data":{"items":[
 {"id":"WO-ENG-0001","status":"verified","created_at":"2026-12-10T00:00:01.000Z", "...":"..."}
],"next_cursor":""}}
```

第一页 `WO-ENG-0003,WO-ENG-0002`，第二页 `WO-ENG-0001`，无重复；第二页 `next_cursor` 为空。

### 9.3 ack

```bash
curl -s -X POST -H "Authorization: Bearer tok-dev" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/ack.json" \
  http://127.0.0.1:18081/api/v1/orders/WO-ENG-0003/ack
```

```json
{"ok":true,"data":{"id":"WO-ENG-0003","status":"acked","ack_by":"U-DEV",
 "ack_at":"2026-12-10T01:06:26.062Z",
 "events":[{"id":"OE-WO-ENG-0003-1","seq":1,"action":"ack","by_user":"U-DEV"}]}}
```

### 9.4 submit 缺字段 → 422（fixes 逐项）

```bash
curl -s -X POST -H "Authorization: Bearer tok-dev" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/submit_missing.json" \
  http://127.0.0.1:18081/api/v1/orders/WO-ENG-0003/submit
```

```json
{"ok":false,"error":"submit 四个字段缺一或为空","code":"ACC-422-001",
 "fixes":["补充 command（可复跑的命令）"]}
```

### 9.5 submit 伪造 evidence_sha → 422（红队关注）

```bash
curl -s -X POST -H "Authorization: Bearer tok-dev" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/submit_fake.json" \
  http://127.0.0.1:18081/api/v1/orders/WO-ENG-0003/submit
```

```json
{"ok":false,"error":"evidence_sha 在证据库中不存在（疑似伪造）","code":"ACC-422-002",
 "fixes":["先 POST /api/v1/evidence/upload，再用返回的 sha256 提交"]}
```

### 9.6 上传两个相同文件 → 同一 evidence_id（幂等）

```bash
curl -s -H "Authorization: Bearer tok-dev" \
  -F "project=ENG" -F "candidate=C-ENG-101" -F "target=WO-ENG-0003" \
  -F "sha256=5a9974f0df857edbefb4bcc1e68fab25922afc10ab7a64c45d93d49b8620c6a8" \
  -F "file=@artifacts/test2/final_ev.txt" \
  http://127.0.0.1:18081/api/v1/evidence/upload
```

```json
{"ok":true,"data":{"evidence_id":"EV-f5cc736f79b2",
 "sha256":"5a9974f0df857edbefb4bcc1e68fab25922afc10ab7a64c45d93d49b8620c6a8",
 "size":62,"stored":true,"idempotent":false,"target":"WO-ENG-0003"}}
```

第二次（不带 `sha256` 字段，验证服务端自行计算）：

```bash
curl -s -H "Authorization: Bearer tok-dev" \
  -F "project=ENG" -F "candidate=C-ENG-101" -F "target=WO-ENG-0003" \
  -F "file=@artifacts/test2/final_ev.txt" \
  http://127.0.0.1:18081/api/v1/evidence/upload
```

```json
{"ok":true,"data":{"evidence_id":"EV-f5cc736f79b2","size":62,
 "stored":false,"idempotent":true,"target":"WO-ENG-0003"}}
```

### 9.7 篡改哈希 → 422

```bash
curl -s -X POST -H "Authorization: Bearer tok-dev" \
  -F "project=ENG" -F "sha256=5a9974f0df857edbefb4bcc1e68fab25922afc10ab7a64c45d93d49b8620c6a8" \
  -F "file=@artifacts/test/ev_bad.txt" \
  http://127.0.0.1:18081/api/v1/evidence/upload
```

```json
{"ok":false,"error":"证据 SHA256 与客户端声明不一致","code":"ACC-422-002",
 "fixes":["服务端复算=26ee0dd9f7c501fa10a8866cb636e30f0453007fa22f24cf52aa207a5ee73b5c，声明=5a9974f0df857edbefb4bcc1e68fab25922afc10ab7a64c45d93d49b8620c6a8；确认文件未被篡改后重传"]}
```

### 9.8 证据复算

```bash
curl -s -H "Authorization: Bearer tok-dev" \
  http://127.0.0.1:18081/api/v1/evidence/EV-f5cc736f79b2/verify
```

```json
{"ok":true,"data":{"evidence_id":"EV-f5cc736f79b2",
 "sha256":"5a9974f0df857edbefb4bcc1e68fab25922afc10ab7a64c45d93d49b8620c6a8",
 "computed_sha256":"5a9974f0df857edbefb4bcc1e68fab25922afc10ab7a64c45d93d49b8620c6a8",
 "match":true,"size":62,"stored_size":62,"blob_exists":true}}
```

### 9.9 非 qs 调 verify → 403

```bash
curl -s -i -X POST -H "Authorization: Bearer tok-dev" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/empty.json" \
  http://127.0.0.1:18081/api/v1/orders/WO-ENG-0003/verify
```

```json
{"ok":false,"error":"仅 qs/admin 可 verify/reopen","code":"ACC-403-001",
 "fixes":["dev/bb/wb 只能 ack/submit；复核请交 qs/admin"]}
```

### 9.10 qs verify → verified（事件 seq 递增）

```bash
curl -s -X POST -H "Authorization: Bearer tok-qs" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/verify_ok.json" \
  http://127.0.0.1:18081/api/v1/orders/WO-ENG-0003/verify
```

提取关键字段：

```text
{'ok': True, 'status': 'verified', 'events': [(1, 'ack'), (2, 'submit'), (3, 'verify')]}
```

### 9.11 复核 reviewer == author → 422

```bash
curl -s -X POST -H "Authorization: Bearer tok-wb" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/review_bad.json" \
  http://127.0.0.1:18081/api/v1/reviews
```

```json
{"ok":false,"error":"reviewer 不能等于 author","code":"ACC-422-001",
 "fixes":["复核必须由另一人执行；换一个 reviewer"]}
```

### 9.12 跨项目 → 404

```bash
curl -s -H "Authorization: Bearer tok-dev" \
  http://127.0.0.1:18081/api/v1/orders/WO-OTHER-0001
```

```json
{"ok":false,"error":"工单不存在","code":"ACC-404-001",
 "fixes":["确认工单 ID 与 token 项目范围"]}
```

### 9.13 审计链复算（骨架修 canonical 后）

```bash
python scripts/verify-audit.py --db artifacts/test2/accepthub.db --json
```

```json
{
  "events": 68,
  "tail_hash": "5fccf73272dd50552386b1d52ccec057cab8fe61222cbdc8c3d8456dcf2caa97",
  "ok": true,
  "problems": []
}
```

### 9.14 HTTP 状态码矩阵

```text
ack 第一次                  -> 200
ack 第二次（重复）          -> 409
submit 缺字段               -> 422
review reviewer==author     -> 422
dev 调 verify               -> 403
跨项目取工单                -> 404
未知 evidence id            -> 404
0 字节上传                  -> 422
>100MB 上传                 -> 413（实测 101MB 文件）
```

### 9.15 批量导入 / runs 计数

```bash
curl -s -X POST -H "Authorization: Bearer tok-dev" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/cases_import.json" \
  http://127.0.0.1:18081/api/v1/cases/import
```

```json
{"ok":true,"data":{"imported":2,"ids":["TC-ENG-0002","TC-ENG-0003"]}}
```

```bash
curl -s -X POST -H "Authorization: Bearer tok-wb" -H "Content-Type: application/json" \
  --data-binary "@artifacts/test/run_bad.json" \
  http://127.0.0.1:18081/api/v1/runs
```

```json
{"ok":false,"error":"passed+failed+blocked 必须等于 case_ids 数量","code":"ACC-422-001",
 "fixes":["当前 passed=1 + failed=1 + blocked=0 = 2，而 case_ids 有 1 条"]}
```

---

## 十、未做到 / 已知限制

1. **未实现 `Idempotency-Key`**：单源契约要求所有 POST 带幂等键，D1 契约未列；本实现只对「证据同 sha」做了内容级幂等，
   工单/交接/复核的重复 POST 仍可能产生重复记录（状态机/唯一 ID 可挡一部分）。
2. **未实现 ETag / If-Match 乐观锁**：D1 契约未要求；工单状态用「事务内 status 复核 + UPDATE WHERE status」兜底。
3. **证据 >100MB 未分片、未流式**：multipart 全量读入内存后校验大小；分片/流式上传、断点续传留 D2。
4. **未做病毒扫描/内容魔数检测**：只按扩展名白名单；D2 接入扫描队列。
5. **`evidence.sha256` 是 001 的全局 UNIQUE**：同 sha 跨项目/跨候选不能各建一条记录；本实现返回 409
   而不是静默复用。若 D2 需要「同一文件绑定多个候选」，需改 001 约束或增加 evidence 引用表。
6. **`target` 没有独立列**：存 `audit_event.detail.payload.target`，`GET /evidence/{id}` 回读审计；
   若审计被清理（虽 001 禁止删）或需要按 target 列表查询，应加列/加表。
7. **交接单 `sha` 未与 `candidate.sha256` 做等值校验**：只校验 64 hex + candidate 属于项目；如需强绑定，
   可加一条「sha == candidate.sha256」校验（当前为兼容手工登记候选，未强制）。
8. **复核的 `reviewer` 未强制等于登录用户**：只校验 `reviewer != author`；若要防冒名，应强制
   `reviewer == auth.user_id`（契约未要求，且可能存在代录场景）。
9. **`assignee=用户ID` 解析为角色过滤**：004 的 `work_order` 只有 `assignee_role`，没有 `assignee_user`；
   `assignee=me` 等价于「当前登录角色」，不是精确到个人。
10. **`runs.env` 未做 test_env 存在性校验**：只要求非空字符串（契约未要求 FK）；`case_ids` / `evidence_ids`
    则做了存在性 + 同项目校验。
11. **`cases.steps/expect` 若客户端传数组**：服务端序列化为 JSON 字符串存储，GET 返回字符串而非数组；
    契约未定义结构化 steps，当前按文本处理。
12. **`GET /orders` 的 `assignee` 用户不存在返回 404**：避免枚举；若前端希望空列表，可改 200+空 items。
13. **项目边界继承骨架语义**：`admin/qs` 或空 `project_ids` = 全项目放行；这是骨架 `auth::in_project` 的定义，
    不是本实现新增。正式环境应确保 token 落 project_ids。
14. **003_perf_index 未在骨架 main 的 migrations 中**：`idx_evidence_proj_server`、`idx_audit_target_seq`
    等性能索引默认不会建；本实现不依赖它们正确性，但大数据量下需要把 003 加入迁移或手工执行。
15. **未实现契约 §8 的 `GET /audit`、`GET /audit/verify` 端点**：不在本次五组业务 API 范围；
    审计写入已实现，`scripts/verify-audit.py` 可离线校验。
16. **未做前端联调**：`web/` 当前仍是本地 mock；本实现只保证 HTTP 契约，未改前端。

---

## 十一、构建/自测可复现命令

```bash
# 1) 建测试库（Python 标准库 sqlite3；路径均在 artifacts/ 下）
python artifacts/seed2.py

# 2) 构建测试服务（骨架 main + 4 个 mount；仅测试用，不替代交付构建）
#    VS 2022 BuildTools 环境下：
#    cl /std:c++17 /utf-8 /I server /I server/third_party \
#       artifacts/test-build/test_main.cpp server/db.cpp server/auth.cpp server/util.cpp \
#       server/store.cpp server/api_orders.cpp server/api_intake.cpp server/api_evidence.cpp \
#       server/api_review.cpp server/third_party/sqlite3.c \
#       /Fe:artifacts/test-build/accepthub-test.exe /link bcrypt.lib ws2_32.lib

# 3) 启动
#    set AH_DATA_DIR=artifacts/test2/data
#    artifacts/test-build/accepthub-test.exe --db artifacts/test2/accepthub.db --host 127.0.0.1 --port 18081

# 4) 全量断言（25 条）
python artifacts/test2/e2e.py

# 5) 审计链
python scripts/verify-audit.py --db artifacts/test2/accepthub.db --json
```

> 本机没有 sqlite3 CLI，测试库/种子数据全部使用 Python 自带 `sqlite3` 模块；未安装额外依赖。
> 源码/文档未写盘符绝对路径，符合 `scripts/check-relative-paths.py` 的基线要求。
