# Docker 不可用：原因与修复 V1.0

> 症状：`docker ps` 报
> `failed to connect to the docker API at npipe:////./pipe/dockerDesktopLinuxEngine: The system cannot find the file specified.`

---

## 一、根因（本机实测）

| 检查项 | 实测结果 | 说明 |
|---|---|---|
| `com.docker.service` | Running | 这只是 Windows 侧的权限辅助服务，**不是 Linux 引擎** |
| Docker Desktop 程序 | **未安装**（`Program Files\Docker\Docker\Docker Desktop.exe` 不存在） | 没有 GUI 就没有 `docker-desktop` 发行版 |
| WSL 发行版 | `Ubuntu2204` Running；`docker-desktop` **Stopped** | 引擎在 `docker-desktop` 里，它没起来 → 命名管道不存在 |
| docker context | 默认指向 `npipe:////./pipe/dockerDesktopLinuxEngine` | 指向一个不存在的端点，所以连不上 |
| WSL Ubuntu 内的 docker | **29.1.3 可用** | 这就是可用的引擎 |

结论：**Windows 侧的 docker CLI 指向了一个没启动的引擎**；而 WSL Ubuntu 里本来就有一套能用的 dockerd。

---

## 二、修复方式（已脚本化）

```powershell
.\scripts\docker-fix.ps1
```

它做三件事（幂等，可反复跑）：

```text
1 在 WSL(Ubuntu2204) 里以「unix socket + tcp 127.0.0.1:2375」启动 dockerd
2 在 Windows 上创建/复用 docker context「wsl」并切过去
3 验证：docker version / docker images
```

**实测输出**：

```text
client=29.10.1 server=29.1.3 os=linux
image: accepthub:b88d78f-20261211-1007 154MB
DOCKER READY ✓
```

---

## 三、过程中踩的两个坑（记录，避免复发）

### 坑 1：在 `daemon.json` 里写 `hosts` 会让 docker 起不来

```text
错误：the following directives are specified both as a flag and in the configuration file: hosts
原因：deb 的 docker.service 启动时已经带了 -H unix:///var/run/docker.sock，
      再在 daemon.json 写 hosts 就冲突
正确做法：不要写 daemon.json；直接以双参数启动：
      dockerd -H unix:///var/run/docker.sock -H tcp://127.0.0.1:2375
```

见 `scripts/wsl-docker-start.sh`。

### 坑 2：WSL 重启后 dockerd 不会自动拉起

WSL 关闭后手动起的 dockerd 会一起退出（命名管道 / 2375 都没了）。
**再跑一次 `.\scripts\docker-fix.ps1` 即可**。

---

## 四、安全说明（必须知道）

| 项 | 说明 |
|---|---|
| 2375 端口 | 只监听 **127.0.0.1**（WSL 内），未加密未鉴权 |
| 暴露范围 | Windows 本机经 WSL localhost 转发访问；**不要**把 2375 映射到局域网 |
| 生产建议 | 生产机请用 Docker Desktop / dockerd + TLS（2376）或仅用 unix socket |

---

## 五、什么时候用哪种方式

| 场景 | 建议 |
|---|---|
| 本机开发、要跑 `docker build/run` | `.\scripts\docker-fix.ps1`（当前方案） |
| 装回 Docker Desktop | 装好后 `docker context use desktop-linux` 切回去 |
| NAS/服务器 | 不涉及本机 Docker，直接用 `packaging/` 里的 compose 与 tar |

---

## 六、验证清单（修好后逐条确认）

```text
[ ] docker version 显示 client + server，且 os=linux
[ ] docker images 能看到 accepthub:* 镜像
[ ] docker run --rm hello-world 能跑通
[ ] docker build 能构建镜像（本仓库：scripts/pack-docker-context.ps1 → docker build）
[ ] 重启 WSL 后知道要重跑 scripts/docker-fix.ps1
```
