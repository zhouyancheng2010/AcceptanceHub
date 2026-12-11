# NAS 部署记录 V1.0（容器形态，本地等价验证）

> 目的：在拿到 NAS 访问方式之前，先用**同一份交付 tar** 在另一台 Docker 引擎上走一遍
> NAS 会做的全部动作，确认"交付物本身可用"，把风险收敛到"环境差异"。
> 结论：**11/11 断言通过**。

---

## 一、被测对象

```text
产物：artifacts/dist/AcceptanceHub-1.0.0-d1d2d54-20261211-1213-docker.tar.gz  （39.7 MB）
BUILD_ID：d1d2d54-20261211-1213
环境：Docker Desktop 引擎（desktop-linux，Linux 容器），非构建时所用的 WSL 引擎
      —— 故意换引擎，模拟"客户机器上没有构建缓存"的干净环境
```

## 二、执行步骤（与 NAS 上完全一致）

```bash
# 1 导入镜像（NAS 上的第一步）
docker load -i AcceptanceHub-1.0.0-d1d2d54-20261211-1213-docker.tar.gz
#   → Loaded image: accepthub:d1d2d54-20261211-1213

# 2 准备数据目录（宿主机），容器重启不丢数据
mkdir -p /volume1/docker/accepthub/data

# 3 启动
docker run -d --name accepthub -p 8080:8080 \
  -e AH_INVITE=<一次性邀请码> -e AH_ALLOW_ENV_INVITE=1 \
  -v /volume1/docker/accepthub/data:/data \
  accepthub:d1d2d54-20261211-1213

# 4 健康检查（实测 2 秒就绪）
curl -fsS http://127.0.0.1:8080/api/v1/health
```

**实测输出**：

```json
{"ok":true,"data":{"version":"1.0.0","build_id":"d1d2d54-20261211-1213","db":"ok","uptime_s":3}}
```

容器状态：`Up (healthy)`，端口映射 `0.0.0.0:8080->8080/tcp`。

## 三、业务闭环（11 项断言，全过）

| # | 断言 | 结果 |
|---|---|---|
| 1 | admin 登录（token 64 位） | PASS 200 |
| 2 | 建项目 | PASS 200 |
| 3 | 建候选（version 必填） | PASS 200 |
| 4 | 建工单 | PASS 200 |
| 5 | **证据挂不存在的 target → 422 ACC-422-005** | PASS |
| 6 | 上传证据（target 存在，服务端复算 sha） | PASS 200 |
| 7 | ack | PASS 200 |
| 8 | **submit（四字段齐全）** | PASS 200 |
| 9 | 审计中无 health 记录（探活不污染） | PASS 0 条 |
| 10 | 审计链全链复算 | PASS events=125 |
| 11 | 运维自检 `/api/v1/api/v1/ops/health` | PASS 200 |

## 四、过程中确认的三个"必须知道"的接口约定

这三个不是缺陷，是设计约束；写下来避免以后重复踩：

| 字段 | 约束 | 违反时 |
|---|---|---|
| `candidate.version` | **必填**（如 `1.0.0`） | 422 ACC-422-001 "version 不能为空" |
| `candidate.sha256` | 同一 SHA 不能重复登记 | 409 ACC-409-002 |
| `order.submit` | 需要 `command` / `before` / `after` / `evidence_sha` **四个字段齐全** | 422 ACC-422-001 列出缺哪个 |

> 第 3 条与标准 §15「证据先行」是一回事：提交必须自带"可复跑命令 + 改前 + 改后 + 证据哈希"。

## 五、NAS 上还需要补的三件事（本地无法验证）

| # | 事项 | 为什么本地测不了 |
|---|---|---|
| 1 | 真实路径 `/volume1/docker/...` 的权限与属主 | 取决于 NAS 用户/ACL |
| 2 | 反向代理（nginx-nas.conf，5443 TLS 终止） | 需要 NAS 的实际证书与端口 |
| 3 | 重启 NAS 后容器自动拉起 | 取决于 NAS 的"开机自启"策略（compose `restart: unless-stopped`） |

对应动作：拿到 NAS 访问方式后，按 `docs/交付_安装包与部署_V1.0.md` §0 执行，并在此文档追加一节「NAS 实机结果」。

## 六、可重跑脚本

```bash
python artifacts/nas-sim/verify_flow.py     # 对已启动的容器跑完整闭环（需先登录 admin）
```

脚本内的断言与本文档表格一一对应。
