# EngRise 整改工单

被测地址：`https://100.123.200.48:5443`　生成时间：2026-12-10
生成方式：AcceptanceHub 部署连通性自检（deploy-smoke.py）+ 人工探测取证

## 怎么接单

- 1. 读本文件，按 severity 从 P0 开始
- 2. 每条先跑 verify 命令，确认当前失败形态（失败输出就是你的起点证据）
- 3. 修改后用同一条命令复跑，变绿再提交
- 4. 提交时附：before/after 响应、执行命令、output_sha256、改动文件
- 5. 验收方会用同一命令复跑，只认命令输出，不认描述

## 工单列表

| ID | 严重度 | 模块 | 标题 | 状态 |
|---|---|---|---|---|
| [WO-ENG-001](WO-ENG-001.md) | P0 | 账号 | 注册接口只接受 application/x-www-form-urlencoded，前端发 JSON 导致注册永久失败 | open |
| [WO-ENG-002](WO-ENG-002.md) | P0 | 账号 | 注册与登录读取的账号集合不一致：同一用户名「已占用」却「不存在」 | open |
| [WO-ENG-003](WO-ENG-003.md) | P0 | 登录体验 | 登录前先做健康探测，探测抖动即判「后端未启动」，真实错误永远看不到 | open |
| [WO-ENG-004](WO-ENG-004.md) | P1 | 账号 | 账号体系分裂 + 客户端存明文口令 | open |
| [WO-ENG-005](WO-ENG-005.md) | P1 | 部署/反代 | HTTPS 连接偶发 TLS 重置（SSL EOF），影响所有 /api 请求 | open |
| [WO-ENG-006](WO-ENG-006.md) | P2 | 数据清理 | 清理探针账号（我方探测产生） | open |
