# WO-ENG-001 注册接口只接受 application/x-www-form-urlencoded，前端发 JSON 导致注册永久失败

| 项 | 值 |
|---|---|
| 严重度 | **P0** |
| 模块 | 账号 |
| 承接角色 | dev |
| 状态 | open |
| 是否阻断 | 是 |

## 复现（先跑这个，失败输出就是你的起点证据）

```bash
curl -k -s -X POST https://100.123.200.48:5443/api/auth/register -H 'Content-Type: application/json' -d '{"name":"probe_json_001","pass":"Probe@12345"}'
curl -k -s -X POST https://100.123.200.48:5443/api/auth/register -H 'Content-Type: application/x-www-form-urlencoded' --data-urlencode 'name=probe_form_001' --data-urlencode 'pass=Probe@12345'
```

## 实际（我方实测）

```text
JSON 请求返回 {"ok":false,"error":"用户名至少 2 个字符"}（name 明明是 13 位）；form-urlencoded 返回 {"ok":true,"uid":"u_6e1afb24a7f713b4"}
```

## 期望

两种编码都能注册成功；或前端改为发送 form-urlencoded；错误提示必须与真实原因一致（不能把编码问题报成用户名长度问题）

## 验收判据（全部满足才算修好）

- [ ] JSON 请求注册新账号返回 ok:true
- [ ] form-urlencoded 请求注册新账号返回 ok:true
- [ ] 同一用户名重复注册返回明确的「已存在」而不是长度错误

## 交单必须附的证据

- before: 两条 curl 的原始输出
- after: 同样两条命令的输出
- 改动文件清单

## 备注

这是排查探针账号 probeuser01 时发现的；该类错误提示会误导所有排障。

---

> 验收方会用**同一条复现命令**复跑，只认命令输出，不认描述。
