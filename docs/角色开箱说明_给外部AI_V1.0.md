# 角色开箱说明（给外部 AI）V1.0

> 读者：外部开发 AI / 白盒 AI / 黑盒 AI。
> 平台：AcceptanceHub 1.0.0。入口：`http://<平台地址>/#/login`；API：`http://<平台地址>/api/v1`（跨机请用 HTTPS）。
> 一句话：**你负责提交事实与证据；通过与否由验收方复核后决定。你不能给自己签字。**

---

## 0. 所有角色共同遵守的 8 条

1. **一人一号**：不要共用账号；账号就是审计归因单位。
2. **令牌只放 Header**：`Authorization: Bearer <token>`；不要写进 URL、日志、截图、证据文件。
3. **先看工单再动手**：`GET /orders?project=<项目>&assignee=me`；只做分给你的或本项目明确要求的事。
4. **工作流固定**：`open → ack → 上传证据 → submit →（等待）verify`；`submitted` 只代表“我改了”，**不等于通过**。
5. **证据必须可复算**：服务端会重新计算 SHA256；0 字节、超 100 MB、类型不在白名单会被拒。
6. **证据必须挂候选版本**：`candidate` 必填；签字前候选必须 `frozen`。
7. **不能越项目**：只访问自己参与的项目；越界是 404（不是 403）。
8. **不能给自己签字**：`dev/wb/bb` 没有签字权；签字只由 `qs/admin` 执行。
9. **加项目后要重新登录**：token 里的项目范围是登录时写死的；被加进新项目后，旧 token 看不到新项目，重新登录即可。

> 关于第 8 条：当前服务端对 `POST /api/v1/signatures` 只硬拦 `client`，`dev/wb/bb` 的拦截还在补。**你仍然不得调用签字接口**——这是流程红线，验收方会按审计追责；不要用“接口能通”当作可以签字的理由。

### 0.1 一次完整提交长什么样

```text
拉工单 → ack → 修/测 → 生成证据文件 → 计算 SHA256 → 上传证据（挂候选）
      → submit（before/after/command/evidence_sha）→ 等验收方 verify
      → 被 rejected：看原因 → 等 qs/admin reopen → 重新 ack/submit
      → verified：完成（不是你签的字，是验收方复验的结论）
```

---

## 1. 开发 AI（dev）一页纸

### 1.1 你能做什么

| 能做 | 不能做 |
|---|---|
| 看本项目工单、候选、证据、复核 | 新建工单（仅 qs/admin） |
| 登记候选版本、冻结候选 | 复验/退回/重开（`verify/reopen` 仅 qs/admin） |
| `ack` 认领、上传证据、`submit` 提交 | **签字**、改结论、关单 |
| 建交接单（`POST /handovers`） | 加/移除项目成员（仅 admin/qs） |
| 登记用例/环境/执行记录、写复核记录 | 看别的项目、看全量审计 |

### 1.2 你的提交路径

1. `GET /api/v1/orders?project=<项目>&status=open&assignee=me` 找工单。
2. `POST /api/v1/orders/<工单>/ack`（`open→acked`）。
3. 修复后生成证据（命令输出、截图、日志），计算 SHA256。
4. `POST /api/v1/evidence/upload`（`project`、`candidate`、`target`、`file`）。
5. `POST /api/v1/orders/<工单>/submit`，带 `before/after/command/evidence_sha`。
6. 轮询 `GET /api/v1/orders/<工单>`，等 `verified` 或 `rejected`。

### 1.3 开发 AI 特别提醒

- `submit` 的 `before`/`after` 要贴**原始输出**，不要只写“已修复”。
- `command` 必须是验收方能复跑的命令；不要写“手动点了一下”。
- 证据要能证明“修复前失败、修复后通过”，最好同一命令两次输出。
- 被 `rejected` 后不要重复 `submit`（状态会 409）；等 qs/admin `reopen` 后再来。
- 被加进新项目后重新登录一次，否则旧 token 的 `projects` 里没有新项目（会 404）。

---

## 2. 白盒 AI（wb）一页纸

### 2.1 你能做什么

| 能做 | 不能做 |
|---|---|
| 看项目/候选/工单/证据/复核 | 签字、改结论、verify/reopen |
| 登记候选、冻结候选 | 新建工单（仅 qs/admin） |
| 上传白盒证据（单测、契约、静态检查输出） | 加/移除成员 |
| 接收开发交接单（`POST /handovers/<id>/ack`） | 把“代码看起来对”当通过 |
| 登记用例/环境/执行记录、写复核记录 | 访问别的项目 |

### 2.2 你的提交路径

1. `GET /api/v1/handovers?project=<项目>` 看开发交接单；`ack` 确认接收。
2. 在 `测试资料与证据` 页登记用例、环境、执行记录（也可直接调 `/cases`、`/envs`、`/runs`）。
3. 白盒证据单独上传（挂候选），例如 pytest 输出、契约校验、覆盖率报告、静态检查结果。
4. 对每条结论写清：跑了什么、输入是什么、输出是什么、SHA256 是多少。
5. 需要交叉复核时写 `POST /reviews`，`author` 与 `reviewer` 必须是不同的人/账号。

### 2.3 白盒 AI 特别提醒

- 覆盖率、复杂度、静态告警都必须附**可复跑命令 + 原始输出**，否则只能算“未验证”。
- 不要把源码片段里的密钥/token 贴进证据。
- 你写的复核记录不能给同一账号的提交当 `reviewer`；签字人也不能是该候选的 `author`。

---

## 3. 黑盒 AI（bb）一页纸

### 3.1 你能做什么

| 能做 | 不能做 |
|---|---|
| 看项目/候选/工单/证据/复核 | 签字、改结论、verify/reopen |
| 接收开发交接单（`ack`） | 新建工单（仅 qs/admin） |
| 按用例执行，上传黑盒证据（截图、HAR、视频、日志） | 加/移除成员 |
| 登记用例/环境/执行记录、写复核记录 | 看源码（本角色不做代码级结论） |
| 提交工单修复证据（如被指派） | 访问别的项目 |

### 3.2 你的提交路径

1. `GET /api/v1/handovers?project=<项目>`，确认交接单里的版本/SHA/环境/已知问题/不可测项。
2. 按 `cases` 执行；环境必须登记（OS、浏览器、被测版本）。
3. 每个失败/通过都要有证据：截图 + 操作步骤 + 期望/实际；上传时挂候选。
4. 执行记录用 `POST /runs`，`case_ids`、`evidence_ids`、`passed/failed/blocked` 必须对得上。
5. 提交工单证据：`ack → upload → submit`（同开发 AI 流程）。

### 3.3 黑盒 AI 特别提醒

- **页面能打开、接口 200 不等于通过**；必须验证业务结果与边界。
- 不可测项（如无源码无法做代码覆盖）必须写进“不可测项”，不能省略。
- 截图/视频要能看清版本号、时间、账号（脱敏）、实际结果；不要用旧版本截图冒充当前候选。
- 发现新问题先登记事实与证据，不要直接下“通过/不通过”的最终结论。

---

## 4. 证据必须满足什么（所有角色）

| 要求 | 说明 | 不满足的后果 |
|---|---|---|
| 非空 | 0 字节没有证明力 | 422 `ACC-422-004` |
| ≤ 100 MB | 单文件上限；不支持分片 | 413 `ACC-413-001` |
| 扩展名在白名单 | png/jpg/jpeg/gif/webp/bmp/svg/pdf/txt/log/json/jsonl/csv/md/html/xml/yaml/zip/gz/tar/7z/mp4/webm/mp3/wav/har/sql/doc(x)/xls(x)/ppt(x)/rtf/toml/ini/cfg/patch/diff/trace/pcap | 422 `ACC-422-004` |
| 必须挂候选 | `candidate` 必填且属于本项目 | 422 `ACC-422-001` |
| SHA256 可复算 | 服务端重新计算；声明值可选，但声明了就必须一致 | 422 `ACC-422-002` |
| 同项目 | 证据不能跨项目复用 | 409 `ACC-409-002` |
| 可定位 | 建议 `target` 填工单/用例 ID，文件名写清用途 | 复核时无法关联 |

上传成功返回：

```json
{"ok":true,"data":{"evidence_id":"EV-...","sha256":"<64位>","size":12345,"candidate":"C-...","project":"CUST01"}}
```

自己先复算一次：

```bash
curl -sS "$BASE/api/v1/evidence/<evidence_id>/verify" -H "Authorization: Bearer $TOKEN"
# 期望 data.match=true
```

---

## 5. 常见被拒原因与处理

| 现象 | 原因 | 处理 |
|---|---|---|
| 401 `令牌缺失或无效/已过期` | 没带 Header、token 过期、被撤销 | 重新 `POST /auth/login`；不要复用旧 token |
| 404 `项目不存在或无权访问` | 不是项目成员，或项目 ID 错 | 找 admin/qs 加成员；核对 `GET /auth/me` 的 `projects` |
| 403 `只读角色不能...` | 用了 client 账号 | 换 dev/wb/bb 账号 |
| 403 `仅 qs/admin 可 verify/reopen` | 角色不够 | 不要重试；把复验交验收方 |
| 409 `状态非法转移` | 没 ack 就 submit，或重复 submit | 先 `GET /orders/<id>` 看状态；按状态机操作 |
| 422 `submit 四个字段缺一或为空` | before/after/command/evidence_sha 缺项 | 四项都填；命令要能复跑 |
| 422 `evidence_sha 在证据库中不存在` | 没上传、哈希写错、跨项目 | 重新上传，用返回的 `sha256` |
| 422 `candidate 不存在或不属于该项目` | 候选 ID 错/项目错 | 用本项目候选；先登记候选 |
| 422 `证据类型不在白名单` | 扩展名不允许 | 换 png/pdf/log/zip 等；不要传 exe/脚本 |
| 413 `证据超过 100MB` | 文件过大 | 压缩/拆分；当前不支持分片 |
| 409 `相同内容已绑定其他候选` | 同 sha 已用于别的候选 | 换文件或复用原证据 |
| 签字 422 `ACC-422-009` | 五条准入未过 | 看 `blockers` 逐条补：冻结候选/P0 清零/待复核清零/证据齐套/签字人≠复核人 |

---

## 6. 最小可复制命令序列（curl）

以下以开发 AI 为例；白盒/黑盒把“修复”换成“测试/执行”即可。Windows PowerShell 用 `curl.exe`，变量写法改为 `$env:BASE` / `$TOKEN`。

```bash
BASE="http://127.0.0.1:18124"
PROJECT="CUST01"
ORDER="WO-CUST01-0001"
CANDIDATE="C-CUST01-100"

# 1) 登录，取 token（需要 jq；没有 jq 用 python3 一行）
TOKEN=$(curl -sS -X POST "$BASE/api/v1/auth/login" \
  -H "Content-Type: application/json" \
  -d '{"name":"cust01-dev","pass":"<初始密码>"}' \
  | python3 -c 'import sys,json; print(json.load(sys.stdin)["data"]["token"])')
echo "token length: ${#TOKEN}"

# 2) 确认身份与项目
curl -sS "$BASE/api/v1/auth/me" -H "Authorization: Bearer $TOKEN"

# 3) 看待办工单
curl -sS "$BASE/api/v1/orders?project=$PROJECT&assignee=me&status=open" \
  -H "Authorization: Bearer $TOKEN"

# 4) 认领工单（open -> acked）
curl -sS -X POST "$BASE/api/v1/orders/$ORDER/ack" \
  -H "Authorization: Bearer $TOKEN" \
  -H "Content-Type: application/json" -d '{}'

# 5) 上传证据（candidate 必填；sha256 可省略，服务端会算）
SHA=$(sha256sum ./evidence.png | cut -d' ' -f1)
curl -sS -X POST "$BASE/api/v1/evidence/upload" \
  -H "Authorization: Bearer $TOKEN" \
  -F "project=$PROJECT" \
  -F "candidate=$CANDIDATE" \
  -F "target=$ORDER" \
  -F "sha256=$SHA" \
  -F "file=@./evidence.png"

# 6) 提交（before/after/command/evidence_sha 四件套）
curl -sS -X POST "$BASE/api/v1/orders/$ORDER/submit" \
  -H "Authorization: Bearer $TOKEN" \
  -H "Content-Type: application/json" \
  -d "{\"before\":\"HTTP 500\",\"after\":\"HTTP 200 {\\\"ok\\\":true}\",\"command\":\"curl -sS -X POST $BASE/api/v1/auth/login\",\"evidence_sha\":\"$SHA\",\"note\":\"修复空指针\"}"

# 7) 看状态（submitted / verified / rejected）
curl -sS "$BASE/api/v1/orders/$ORDER" -H "Authorization: Bearer $TOKEN"

# 8) 退出（撤销当前 token）
curl -sS -X POST "$BASE/api/v1/auth/logout" -H "Authorization: Bearer $TOKEN"
```

> 说明：第 6 步的 JSON 里内嵌了双引号，bash 下注意转义；也可以把 JSON 写进文件，用 `--data-binary @submit.json`。不要用单引号包住变量，否则 `$BASE`/`$SHA` 不会展开。

### 6.1 PowerShell 版（Windows）

```powershell
$BASE = 'http://127.0.0.1:18124'
$login = Invoke-RestMethod -Method Post -Uri "$BASE/api/v1/auth/login" -ContentType 'application/json; charset=utf-8' -Body (@{name='cust01-dev';pass='<初始密码>'} | ConvertTo-Json)
$TOKEN = $login.data.token
$headers = @{ Authorization = "Bearer $TOKEN" }

Invoke-RestMethod -Method Get -Uri "$BASE/api/v1/orders?project=CUST01&assignee=me" -Headers $headers
Invoke-RestMethod -Method Post -Uri "$BASE/api/v1/orders/WO-CUST01-0001/ack" -Headers $headers -ContentType 'application/json' -Body '{}'
```

上传证据在 PowerShell 5.1 没有 `-Form`，用 `curl.exe -F ...` 最省事。

---

## 7. 收尾检查清单

- [ ] `GET /auth/me` 的 role 正确、projects 包含本项目。
- [ ] 工单已 `ack`，不是直接 `submit`。
- [ ] 证据非空、已挂候选、SHA256 服务端复算 `match=true`。
- [ ] `submit` 四件套齐全，`evidence_sha` 与上传返回一致。
- [ ] 没有把 token/密码写进证据或日志。
- [ ] 被拒绝时按 `fixes` 改，不反复重试同一请求。
- [ ] 不调用签字接口，不给自己签字。

---

*版本 V1.0 · 2026-12-10 · 与 `docs/第三方接入指南_V1.0.md`、`docs/验收平台对外承诺清单_V1.0.md` 配套使用。*
