# API 契约 D1（单一真源）V0.1

> 目标：让"一个项目的完整开发记录与过程对接"全部落在系统内。
> 形态：单二进制 C++（cpp-httplib + SQLite + 自研 SHA256），`/api/v1` 前缀。
> 鉴权：登录换 token（`Authorization: Bearer <token>`），token 绑定 `user_id + role + project_ids`。

---

## 0. 通用约定

| 项 | 约定 |
|---|---|
| Base | `https://host:5443/api/v1`（反代到本服务 8080） |
| 编码 | 请求/响应均 `application/json; charset=utf-8`（**不接受 form-urlencoded**，见 DEP-B35） |
| 错误体 | `{"ok":false,"error":"人类可读","code":"ACC-401-001","fixes":["下一步"]}` |
| 成功体 | `{"ok":true,"data":{...}}` |
| 分页 | 游标：`?cursor=<opaque>&limit=50`；响应含 `next_cursor`（**禁止 offset**，见 PERF-B14） |
| 时间 | 服务端时间为准，ISO8601 带时区；客户端时间仅记录不采信 |
| 审计 | 所有写操作落 `audit_event`（append-only 哈希链） |

---

## 1. 健康

```
GET /api/v1/health
→ 200 {"ok":true,"data":{"version":"1.0.0","db":"ok","uptime_s":123}}
```
**不要求鉴权**；不得返回内部路径或配置。

---

## 2. 鉴权

```
POST /api/v1/auth/login   {name, pass}
→ 200 {"ok":true,"data":{"token":"...","uid":"u_x","name":"...","role":"dev","projects":["ENG"]}}
→ 200 {"ok":false,"error":"账号不存在"|"密码错误","code":"ACC-401-002"}

POST /api/v1/auth/logout  (Bearer)
GET  /api/v1/auth/me      (Bearer) → 200 {"ok":true,"data":{uid,name,role,projects}}

POST /api/v1/auth/password (Bearer) {old, new}
POST /api/v1/auth/register {name, pass, invite}   // 需邀请码，禁止开放注册
```

**硬规则**：账号唯一真源在此（DEP-B34）；客户端不得本地开户；令牌可撤销（API-B30）。

---

## 3. 工单（work_order）

```
GET  /api/v1/orders?project=ENG&assignee=me&status=open&cursor=&limit=50
→ 200 {"ok":true,"data":{"items":[{id,title,severity,module,assignee_role,status,
        project,blocking,reproduce[],actual,expected,acceptance[],evidence_required[],
        ack_by,ack_at,created_at}],"next_cursor":"..."}}

POST /api/v1/orders            (qs/admin) 新建工单
GET  /api/v1/orders/{id}       详情（含 submits/verifies 时间线）
POST /api/v1/orders/{id}/ack      {by}                    open→acked
POST /api/v1/orders/{id}/submit   {before,after,command,evidence_sha,note}
                                                          acked→submitted
POST /api/v1/orders/{id}/verify   {result:"verified"|"rejected",note}
                                                          submitted→verified/rejected（仅 qs/admin）
POST /api/v1/orders/{id}/reopen   {note}                  rejected→open（仅 qs/admin）
```

校验：
- `submit` 四个字段缺一 → `422`，`fixes` 逐项列出
- `evidence_sha` 必须 64 位 hex，且**服务端能查到该 sha 的 evidence 记录**（防伪造，红队漏洞）
- 状态非法转移 → `409`
- `dev/bb/wb` 调 `verify` → `403`

---

## 4. 交接单（handover）

```
GET  /api/v1/handovers?project=ENG
POST /api/v1/handovers      (dev)   {candidate, sha, to[], artifacts, env, accounts,
                                     known_issues, untestable, contact}
POST /api/v1/handovers/{id}/ack     {by}      // 黑盒/白盒确认接收
```
校验：`sha` 64 位 hex；`to` 非空；`artifacts/env` 非空（DEP 交接单要求）。

---

## 5. 测试资料（intake）

```
GET  /api/v1/cases?project=ENG
POST /api/v1/cases          {id,name,target,type,steps,expect,candidate}
POST /api/v1/cases/import   批量（JSON 数组，>1000 条必须分批或异步）

GET  /api/v1/envs
POST /api/v1/envs           {name,os,browser,build,account}

GET  /api/v1/runs
POST /api/v1/runs           {candidate,executor,env,case_ids[],evidence_ids[],
                             passed,failed,blocked,note}
   校验：passed+failed+blocked == len(case_ids)；evidence_ids 非空
```

---

## 6. 证据（evidence + blob）

```
POST /api/v1/evidence/upload   multipart/form-data
  字段：project, candidate, target（订单/验收点 ID）, file
→ 200 {"ok":true,"data":{"evidence_id":"EV-x","sha256":"...","size":123,"stored":true}}
  服务端必须：计算 SHA256 → 与客户端声明比对 → 不一致 422
              同 sha 同候选已存在 → 返回已有记录（幂等，不重复入库）
              内容寻址存储 blobs/<前2位>/<sha256>

GET  /api/v1/evidence/{id}            元数据
GET  /api/v1/evidence/{id}/content    下载（校验权限）
GET  /api/v1/evidence/{id}/verify     服务端重算 sha256 并比对 → {ok, sha256, match}
```

**规则**：0 字节拒收；类型白名单；>100MB 分片；病毒扫描排队（D2）。

---

## 7. 复核（review）

```
POST /api/v1/reviews   {subject,author,reviewer,method,evidence,verdict}
   校验：reviewer != author；evidence 必须含可复算特征（哈希/命令/数字）；
         verdict ∈ {一致,不一致,无法判定}
GET  /api/v1/reviews?subject=F-0004
```

---

## 8. 审计（append-only）

```
GET /api/v1/audit?target=F-0004&cursor=   → 时间线
GET /api/v1/audit/verify                  → 重算整链，返回 {ok, broken_at}
```
每条含：`seq, prev_hash, hash, at, actor, token_id, action, target, payload_hash`。
**禁止 UPDATE/DELETE**（DB 触发器已实现）。

---

## 9. 附件与表（D1 迁移）

```sql
work_order(id, project_id, title, severity, module, assignee_role, status,
           blocking, reproduce_json, actual, expected, acceptance_json,
           evidence_required_json, ack_by, ack_at, created_at)
order_event(id, order_id, seq, action, by_user, at, payload_json)
handover(id, project_id, candidate_id, sha256, to_json, artifacts, env,
         accounts, known_issues, untestable, contact, from_user, at, ack_by, ack_at)
test_case(id, project_id, name, target, type, steps, expect, candidate_id, at)
test_env(id, project_id, name, os, browser, build, account, at)
test_run(id, project_id, candidate_id, executor, env, case_ids_json,
         evidence_ids_json, passed, failed, blocked, note, at)
review_record(id, project_id, subject, author, reviewer, method, evidence,
              verdict, at)
api_token(id, user_id, project_ids_json, role, token_hash, expires_at, revoked_at)
```

---

## 10. 不变量（服务端强制）

```text
1 所有查询带 project_id 边界（越权 → 404 而非 403，避免探测）
2 dev/bb/wb 不得 verify/close/sign（403）
3 证据 sha256 由服务端复算，客户端声明只作比对
4 状态转移只允许声明内（409）
5 所有写入 append-only 审计，含 token_id
6 注册必须持邀请码（INVITE_CODE），禁止开放注册
```
