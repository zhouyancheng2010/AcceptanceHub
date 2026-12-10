# WO-ENG-005 HTTPS 连接偶发 TLS 重置（SSL EOF），影响所有 /api 请求

| 项 | 值 |
|---|---|
| 严重度 | **P1** |
| 模块 | 部署/反代 |
| 承接角色 | dev |
| 状态 | open |
| 是否阻断 | 否 |

## 复现（先跑这个，失败输出就是你的起点证据）

```bash
for i in 1..10: openssl s_client -connect 100.123.200.48:5443 -servername 100.123.200.48 </dev/null 2>&1 | grep -E 'CONNECTED|error'
for i in 1..10: curl -k -o /dev/null -w '%{http_code} %{time_connect}s %{time_total}s\n' https://100.123.200.48:5443/api/health
```

## 实际（我方实测）

```text
10 次中约 1–2 次握手被重置；偶发耗时 4–5s
```

## 期望

TLS 握手成功率高（≥99%）、P95 建连 <300ms；反代与后端保持长连接，避免每次重建

## 验收判据（全部满足才算修好）

- [ ] 100 次探测成功 ≥99 次
- [ ] P95 time_total ≤ 800ms
- [ ] 无 SSL EOF 记录（或明确说明是限流/防爆破机制导致并调参）

## 交单必须附的证据

- 探测脚本输出（100 次统计）
- 反代配置片段
- NAS 上 CPU/连接数监控截图

## 备注

可能是 NAS 反代限流、Tailscale 中继抖动或后端 worker 数不足；需现场确认。

---

> 验收方会用**同一条复现命令**复跑，只认命令输出，不认描述。
