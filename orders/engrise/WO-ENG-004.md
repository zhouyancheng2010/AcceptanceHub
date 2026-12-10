# WO-ENG-004 账号体系分裂 + 客户端存明文口令

| 项 | 值 |
|---|---|
| 严重度 | **P1** |
| 模块 | 账号 |
| 承接角色 | dev |
| 状态 | open |
| 是否阻断 | 是 |

## 复现（先跑这个，失败输出就是你的起点证据）

```bash
浏览器控制台执行：JSON.stringify(Object.keys(localStorage).filter(k=>/user|auth|api/i.test(k)))
在登录页 F12 → Application → Local Storage，查看是否存在含账号/口令的键（如 ees:users）
```

## 实际（我方实测）

```text
前端 localStorage 内保存账号集合（含口令），服务端另有一套账号；网页注册的账号桌面版不认，反之亦然
```

## 期望

账号唯一真源在服务端；客户端只存 token 与偏好，不存口令；存量本地账号一次性迁移（强制改密）

## 验收判据（全部满足才算修好）

- [ ] localStorage / IndexedDB / cookie（非 httpOnly）中检索不到任何口令字段
- [ ] 同一账号在 Web 与桌面端都能登录
- [ ] 存量本地账号有迁移路径且迁移幂等

## 交单必须附的证据

- localStorage 键值与内容截图（口令打码）
- 服务端 users 表结构
- 迁移脚本与执行记录

## 备注

对应 DEP-B34/B37；这也是我们自己在验收平台里要守的规则。

---

> 验收方会用**同一条复现命令**复跑，只认命令输出，不认描述。
