# 审计链 canonical 规范 V0.1（单一真源）

> 背景：后端骨架与业务 API 各自实现了 `append_audit`，导致 54 条审计里 **43 条哈希不匹配**。
> 根因：**同一个哈希，两套 canonical**。本文件把 canonical 定死，验收脚本与后端实现都以此为准。

---

## 一、唯一真源

```text
参考实现：scripts/verify-audit.py（Python，标准库，已长期用于校验）
任何后端实现（C++/其他）必须产出与它逐字节一致的 canonical
```

---

## 二、canonical 定义（逐字）

对一条审计事件，取**除 `hash` 外的 9 个字段**：

```text
seq, prev_hash, at, actor, role, action, target, detail, server_at
```

序列化为 JSON：

```text
json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
```

| 规则 | 说明 |
|---|---|
| `ensure_ascii=False` | **中文原样输出 UTF-8，不转 `\uXXXX`** |
| `sort_keys=True` | 键按字典序升序：`action, actor, at, detail, prev_hash, role, seq, server_at, target` |
| `separators=(",", ":")` | **无空格**：`{"a":1,"b":2}` |
| 编码 | UTF-8，无 BOM |
| 哈希 | `sha256(canonical).hexdigest()` → 64 位小写 hex |

示例（一条真实记录）：

```json
{"action":"order.ack","actor":"dev-ai","at":"2026-12-10T09:00:00+08:00","detail":"WO-ENG-001","prev_hash":"000…000","role":"dev","seq":1,"server_at":"2026-12-10T01:00:00Z","target":"WO-ENG-001"}
```

哈希 = `sha256(上述字节)`。

---

## 三、写入顺序（**最容易错的地方**）

```text
1. seq = SELECT COALESCE(MAX(seq),0)+1 FROM audit_event        ← 先取号
2. prev_hash = 上一行的 hash（首条为 64 个 "0"）                 ← 先取前驱
3. canonical = 上述 9 字段（含 seq 与 prev_hash）                 ← 用 1、2 的值参与哈希
4. hash = sha256(canonical)
5. INSERT（seq, prev_hash, hash, 9 字段）
```

**错误做法**：先 INSERT 拿到 rowid/自增 seq，再回填 hash。
→ 会导致 `seq` 参与哈希时与最终值不一致，必然校验失败。

并发下取号必须与插入在同一事务（`BEGIN IMMEDIATE`），否则会出现两条相同 seq。

---

## 四、常见不一致（按出现频率）

| 现象 | 原因 |
|---|---|
| 中文被转成 `\uXXXX` | 用了 `ensure_ascii=True`（Python 默认）或 C++ 手写转义 |
| 键顺序不同 | 未排序；C++ 用 `std::map` 可按字典序，`unordered_map` 不行 |
| 多了空格 | 分隔符用了 `", "` / `": "` |
| 少了/多了字段 | 忽略了 `server_at`，或把 `hash` 也算进去了 |
| seq 对不上 | 先插入后回填 |
| 时间格式不同 | `at` 带毫秒而 `server_at` 不带（两字段都要按 ISO8601 存原值） |

---

## 五、C++ 实现要点（给骨架参考）

```cpp
// 键必须按字典序拼接，且值必须 JSON 转义（仅 " \ 控制字符；中文原样 UTF-8）
static std::string canonical(const AuditRec& r) {
  // 注意顺序：action, actor, at, detail, prev_hash, role, seq, server_at, target
  return "{\"action\":"   + jstr(r.action)   +
         ",\"actor\":"    + jstr(r.actor)    +
         ",\"at\":"       + jstr(r.at)       +
         ",\"detail\":"   + jstr(r.detail)   +
         ",\"prev_hash\":"+ jstr(r.prev_hash)+
         ",\"role\":"     + jstr(r.role)     +
         ",\"seq\":"      + std::to_string(r.seq) +
         ",\"server_at\":"+ jstr(r.server_at)+
         ",\"target\":"   + jstr(r.target)   + "}";
}
```

`jstr` 必须：输出双引号包裹、转义 `"` `\` 与 <0x20 的控制字符、**中文原样透传**（不转 \u）。

---

## 六、验证方式（必须跑）

```bash
python scripts/verify-audit.py --db data/accepthub.db
# 期望：AUDIT CHAIN OK
```

CI/交付前必须跑；失败即阻断（审计不可信 = 验收结论不可信）。

---

## 七、当前状态

| 实现 | 状态 |
|---|---|
| `scripts/verify-audit.py` | ✅ 参考实现 |
| 业务 API（`store.cpp`，五组事件） | ✅ 已按本规范实现并通过复算 |
| 骨架 `db.cpp::ahdb::append_audit` | ❌ **待修**（`prev\x1f at\x1f…` 拼接，与规范不一致） |

修复后需重跑：`python scripts/verify-audit.py --db <测试库>` → 必须 `AUDIT CHAIN OK`。
