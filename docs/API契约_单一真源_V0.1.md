# API 契约（单一真源）V0.1

> 本文件是**端点与错误码的唯一真源**，其余文档只引用，不复述。
> 所有实现（C++ 服务、CLI、探测器）以此为准；变更必须改本文件版本号。

---

## 一、通用约定

| 项 | 约定 |
|---|---|
| 基础路径 | `/api/v1` |
| 传输 | HTTP/1.1，JSON（`application/json; charset=utf-8`） |
| 认证 | `Authorization: Bearer <token>`，令牌内含 `sub / role / project_ids[]` |
| 角色 | `dev` · `wb` · `bb` · `qs`（验收方）· `probe`（探测器） |
| 时间 | 一切以**服务端接收时间**为准；客户端时间放 `client_at`，偏差 > 5 分钟回 `X-Clock-Skew: <ms>` |
| 并发 | 可变对象返回 `ETag: W/"<version_no>"`；写操作必须带 `If-Match`，不匹配 → `409` |
| 幂等 | 所有 POST 必须带 `Idempotency-Key`（请求体哈希），重复提交返回首次结果 |
| 分页 | 游标式：`?limit=50&cursor=<id>`，**强制 `ORDER BY id ASC`**（保证可复现） |
| 冻结 | 候选进入签字窗口后，该候选的写操作 → `423` |

---

## 二、错误格式（problem+json）

```json
{
  "code": "ACC-422-001",
  "message": "证据缺少候选版本绑定",
  "fixes": [
    { "field": "evidence[0].candidate", "expected": "a91f4c2e…", "actual": "空",
      "hint": "先调 GET /candidates?project=ENG 取冻结版本" }
  ],
  "doc": "条款 AUTH-003 / 标准 §9.3",
  "trace_id": "01HQ…"
}
```

**规则**：`fixes` 必须能直接指导下一步动作；只有"错了"没有"怎么改"的响应视为缺陷。

### 错误码表

| 码 | HTTP | 含义 |
|---|---|---|
| ACC-400-001 | 400 | 参数非法（字段未知/类型不符） |
| ACC-401-001 | 401 | 令牌缺失或无效 |
| ACC-403-001 | 403 | 角色无权写该段（如开发写裁决区） |
| ACC-403-002 | 403 | 跨项目访问 |
| ACC-404-001 | 404 | 对象不存在 |
| ACC-409-001 | 409 | 版本冲突（If-Match 不匹配） |
| ACC-410-001 | 410 | 证据已被取代（superseded） |
| ACC-412-001 | 412 | 前置条件不满足（如未冻结候选就提交结论） |
| ACC-413-001 | 413 | 证据超过大小上限 |
| ACC-422-001 | 422 | 缺候选版本绑定 |
| ACC-422-002 | 422 | 缺证据哈希或哈希不匹配 |
| ACC-422-003 | 422 | 缺 trace（无证据时必填执行轨迹） |
| ACC-422-013 | 422 | 事实谓词不在受控词表 |
| ACC-423-001 | 423 | 候选处于冻结窗口 |
| ACC-429-001 | 429 | 写入过载，请退避重试（带 `Retry-After`） |

---

## 三、端点清单（v0.1，共 21 个）

### 项目与候选

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| GET | `/projects` | 全部 | 项目列表（分页） |
| POST | `/projects` | qs | 新建项目 |
| GET | `/projects/{p}/candidates` | 全部 | 候选列表 |
| POST | `/projects/{p}/candidates` | qs | 登记候选（version + sha256 必填，重复 → 409） |
| GET | `/candidates/{id}` | 全部 | 候选详情（含 env、冻结状态） |

### 证据

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| POST | `/candidates/{id}/evidence` | wb / bb / dev / probe | 流式上传，边传边算 SHA256；返回 `id` 与 `sha256` |
| GET | `/evidence/{id}` | dev / wb / bb / qs | 元数据（按敏感级返回不同字段） |
| GET | `/evidence/{id}/blob` | 依敏感级 | 下载原文；`sensitive` 需二次确认头 |

### 事实（Fact Schema）

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| POST | `/candidates/{id}/facts` | probe / wb / bb | 批量写入（JSONL），逐条校验谓词与类型；返回受理/拒收明细 |
| GET | `/candidates/{id}/facts` | 全部 | 查询；`?subject=&predicate=` |

### 缺口

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| GET | `/projects/{p}/findings` | 全部 | 列表；`?sev=&stage=&owner=` |
| POST | `/projects/{p}/findings` | wb / bb | 登记（事实区）；必须带候选与证据或 trace |
| PATCH | `/findings/{id}` | 分段授权 | 事实区 wb/bb、责任区 dev、裁决区 qs；`If-Match` 必填 |
| POST | `/findings/{id}/reverify` | wb / bb | 复验：必须指定**新候选**，否则 412 |

### 门禁 / 签字 / 冻结

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| POST | `/candidates/{id}/gates/evaluate` | qs | 评估四类门禁，返回结论与缺口 |
| POST | `/signatures` | qs | 签字：开启冻结窗口 + 写快照哈希 |
| POST | `/signatures/{id}/release` | qs | 结束冻结窗口 |
| GET | `/candidates/{id}/snapshot` | qs | 验收快照（manifest 引用，不复制大文件） |

### 标准与视图

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| GET | `/projects/{p}/standards` | 全部 | **角色视图**：`?role=bb&module=&expand=0`；黑盒不返回实现类条款 |
| POST | `/packs/import` | qs | 导入标准包（先校验判定方式，缺失整包拒收） |
| POST | `/projects/{p}/binding` | qs | 冻结项目绑定（包版本 + 裁剪 + 私有条款 → 哈希） |

### 报告与审计

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| POST | `/reports` | qs | 生成报告（异步），绑定 `snapshot_id` |
| GET | `/reports/{id}` | 全部 | 取报告；含"未验证项"清单 |
| GET | `/audit` | qs | 审计事件（分页） |
| GET | `/audit/verify` | qs | 校验审计链，返回尾哈希与首个断裂点 |

---

## 四、三段授权的执行规则（服务端强制）

```text
事实区（title/复现/期望/实际/证据ID）  → wb, bb
责任区（fix_note/fix_evidence/fix_version）→ dev
裁决区（sev 终值/stage/verdict_note）  → qs
```

- 越段写入 → `403 ACC-403-001`，**不看字段内容，只看段**；
- 探测器（probe）只能写事实与证据，不能写缺口结论；
- 签字只属于 qs，其他角色一律 403。

---

## 五、CLI 与 API 的关系

```text
accepthub submit --role wb --file evidence.json   →  等价 POST /findings + /evidence
accepthub pull   --role dev --status open         →  等价 GET /findings?stage=open
accepthub facts  --candidate C-ENG-101 --in f.jsonl → 等价 POST /facts
accepthub verify-audit                            →  等价 GET /audit/verify
```

**CLI 不是第二套实现**：它只做参数拼装与输出格式化，校验与权限全在服务端。

---

## 六、必须用桩实现先跑通的三条链路（C2 契约先行）

```text
① 登记候选 → 写事实 → 规则命中 → 生成缺口（含证据）
② 缺口修复 → 换候选复验 → 关闭
③ 门禁评估 → 冻结 → 签字 → 生成报告（带快照哈希）
```

三条链路跑通后，才允许接真实探测器。

---

## 七、契约的验收标准

- [ ] 21 个端点有请求/响应示例（OpenAPI 文件另出）
- [ ] 15 个错误码都有 `fixes` 示例
- [ ] 三段授权在服务端有测试用例（越段必 403）
- [ ] 冻结窗口在并发测试里生效（签字期间写入必 423）
- [ ] 幂等键重复提交返回同一结果（而不是新建）
