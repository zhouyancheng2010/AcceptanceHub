# Windows 防火墙弹窗：为什么点不了"允许"、怎么处理 V0.1

> 现象：跑 `accepthub-server.exe` 时弹出「Windows 安全中心 · 是否允许专用网络访问此应用？」，
> 提示「此设置由你的组织进行管理」，**允许/取消按钮都是灰的**。

---

## 一、为什么按钮是灰的

不是 bug：这台机器的防火墙规则被**策略托管**（组策略 / Intune / 域控 / 安全软件下发的基线）。
托管状态下，用户无权在弹窗里放行，只有管理员能改。

**这不影响本机使用**——Windows 防火墙不过滤 `127.0.0.1`（回环）。实测：

```text
GET http://127.0.0.1:18124/api/v1/health  → 200 {"ok":true,...}
GET http://127.0.0.1:18124/api/v1/auth/me → 401（未带 token，符合预期）
```

---

## 二、弹窗怎么关掉

| 做法 | 说明 |
|---|---|
| `Alt + F4` 关掉当前窗口 | 只是关弹窗，服务进程还在跑 |
| 任务管理器结束 `accepthub-server.exe` | 服务会停，需要重启时再起 |
| 点右上角 × | 部分系统版本可用 |

**关掉弹窗不会影响 127.0.0.1 访问。**

---

## 三、怎么让它不再弹（推荐做法）

```text
服务默认只监听回环：--host 127.0.0.1
本机/单机测试、CI、演示  → 都用 127.0.0.1，永不触发弹窗
需要让局域网/容器访问时 → 显式 --host 0.0.0.0（此时才需要放行规则）
```

启动时应打印一行明确的绑定信息，便于排查：

```text
[accepthub] listening on http://127.0.0.1:18124  (loopback only, no firewall prompt)
[accepthub] listening on http://0.0.0.0:18124    (LAN mode: firewall rule may be required)
```

---

## 四、确实需要跨机访问时（三种办法，按可用性排序）

### 1. Tailscale（本机已有，最省事）
把服务绑 `127.0.0.1`，用 `tailscale serve` 或直接绑 Tailscale IP：
```powershell
.\accepthub-server.exe --host 100.x.y.z --port 18124
```
Tailscale 流量走虚拟网卡，通常不受入站策略拦截。

### 2. 管理员加一条入站规则（需 IT）
```powershell
New-NetFirewallRule -DisplayName "AcceptanceHub 18124" -Direction Inbound `
  -Protocol TCP -LocalPort 18124 -Action Allow -Profile Private
```
托管策略下这条可能被 GPO 覆盖，需要 IT 在域级别加。

### 3. 反代（部署形态本来的做法）
在 NAS 上用 Nginx/Traefik 反代到容器内的 `127.0.0.1:18124`，
只暴露 443/5443；本机测试仍走回环，不涉及 Windows 防火墙。

---

## 五、顺带发现：端口 8080 已被占用

```text
8080 当前监听者：java（PID 4884）→ 是另一个服务（Tomcat 类），
所以 http://127.0.0.1:8080/* 返回的是它的 404 页面，不是我们的后端。
```

这也是我们在 EngRise 上看到"L4 404"的同一类陷阱：**请求打到了别的服务**。

**约定**：AcceptanceHub 后端默认端口改为 **18124**（避开 8080 常见冲突），
启动时若端口被占，必须**明确报错并退出**，不许静默换端口。

---

## 六、对应基线条目（新加 DEP-B41）

| ID | 条目 | 判据 |
|---|---|---|
| DEP-B41 | 服务默认只监听回环，跨机访问需显式开启 | 默认 `--host 127.0.0.1`；`--host 0.0.0.0` 时必须打印警告并给出防火墙命令；端口占用时明确报错退出；启动日志打印实际绑定地址 |
