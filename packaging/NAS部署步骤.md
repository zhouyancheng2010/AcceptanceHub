# AcceptanceHub NAS 部署步骤（Synology DS923+ / Docker / 对外 5443）

> 目标：把 `AcceptanceHub-<Version>-<BuildId>-docker-image.tar.gz` 导入群晖，容器起在 8080
> （仅宿主回环），对外用 5443/TLS 反向代理；用 `/api/v1/health` 的 `build_id` 判断版本。
>
> 前置：群晖已装「Container Manager（Docker）」；已获得 tar.gz 与同目录的 `SHA256SUMS.txt`；
> 有一个可用于 5443 的证书（DSM 自带 Let's Encrypt 或企业证书均可）。

---

## 第 1 步：校验并导入镜像（导入 tar → 建容器）

1. 用 File Station 把 tar.gz 上传到 NAS，例如 `/volume1/docker/accepthub/`。
2. SSH 登录 NAS（控制面板 → 终端机与 SNMP → 启用 SSH），切换 root：

   ```bash
   sudo -i
   cd /volume1/docker/accepthub
   ```

3. **先校验再导入**（哈希必须与 `SHA256SUMS.txt` 里对应行一致）：

   ```bash
   sha256sum AcceptanceHub-1.0.0-<build_id>-docker-image.tar.gz
   # 与 SHA256SUMS.txt 中该行比对；不一致就重新拷贝，不要继续
   ```

4. 导入镜像并确认 tag：

   ```bash
   docker load -i AcceptanceHub-1.0.0-<build_id>-docker-image.tar.gz
   docker images | grep accepthub
   # 期望看到：accepthub   1.0.0-<build_id>   ...   以及 accepthub:1.0.0
   ```

5. 准备数据目录（命名卷也行，见下）：

   ```bash
   mkdir -p /volume1/docker/accepthub/data
   ```

---

## 第 2 步：建容器

把仓库里的 `packaging/docker-compose.yml` 上传到 `/volume1/docker/accepthub/`，然后：

```bash
cd /volume1/docker/accepthub

# 必填：邀请码；可选：令牌有效期（小时）
export AH_IMAGE=accepthub:1.0.0-<build_id>
export AH_INVITE='换成你的邀请码'
export AH_TOKEN_TTL_HOURS=720

docker compose -f docker-compose.yml up -d
docker compose -f docker-compose.yml ps      # 期望 State=healthy（start_period 30s 后）
```

说明：

- compose 默认把 8080 绑在 `127.0.0.1`，外部必须经 5443 反代；
- 数据默认在命名卷 `accepthub_data`（容器内 `/data`）。想直接在 File Station 看到
  `accepthub.db`，把 compose 里 `- accepthub_data:/data` 换成
  `- /volume1/docker/accepthub/data:/data`；
- 首次启动会自动执行 `db/*.sql` 迁移，日志里能看到 `[migrate]`。

常用运维命令：

```bash
docker logs -f accepthub                 # 后端 + nginx 日志（都走 stdout/stderr）
docker exec accepthub curl -fsS http://127.0.0.1:8080/api/v1/health
docker compose -f docker-compose.yml restart
```

---

## 第 3 步：配置 5443 反向代理

### 方式 A（推荐）：DSM 自带反向代理（TLS 在 DSM 终止）

1. 控制面板 → 登录门户 → 高级 → 反向代理 → 新增；
2. 源：协议 `HTTPS`，主机名 `*`（或你的 DDNS 域名），端口 `5443`；
3. 目的地：协议 `HTTP`，主机名 `127.0.0.1`，端口 `8080`；
4. 保存后，在「自定义标题」里建议加：
   - `X-Forwarded-Proto: https`
   - `X-Forwarded-Port: 5443`
5. 证书：控制面板 → 安全性 → 证书，把证书绑定到该反代规则。

> 若上传大文件（证据包）报 413：DSM 反向代理默认限制较小，改在
> `/usr/syno/etc/www/` 下的反代配置里加 `client_max_body_size 64m;`，
> 或改用方式 B 的自管 nginx。

### 方式 B：用 `packaging/nginx-nas.conf` 自管 nginx（TLS 终止写法已给出）

把文件里的 `<NAS_IP>` / `<CERT_PATH>` / `<KEY_PATH>` 替换后，放进自建 nginx 的
`conf.d/`，`nginx -t && nginx -s reload`。文件里还给了 **TLS 直通**（`stream {}`）的注释版
写法：直通要求证书在容器/后端侧，本镜像默认不带 TLS，需要先改容器内 nginx 配置，
一般不需要。

---

## 第 4 步：验证（五步，缺一不可）

```bash
# 1) 容器健康（不看 200 就下结论）
docker inspect --format '{{.State.Health.Status}}' accepthub      # 期望 healthy

# 2) 健康接口直连（容器端口）
docker exec accepthub curl -fsS http://127.0.0.1:8080/api/v1/health

# 3) 健康接口走宿主 8080
curl -fsS http://127.0.0.1:8080/api/v1/health

# 4) 对外 5443（TLS + 反代，证书可以是自签，-k 只用于验证链路）
curl -kfsS https://127.0.0.1:5443/api/v1/health

# 5) 首页与静态资源
curl -kfsS https://127.0.0.1:5443/ | head -c 200
```

期望的 health 返回（字段名即契约，缺一即视为部署失败）：

```json
{"ok":true,"data":{"version":"1.0.0","build_id":"<build_id>","db":"ok","uptime_s":12.3}}
```

**版本判定**：`build_id` 必须等于安装包文件名里的 `<build_id>`（本包为
`AcceptanceHub-1.0.0-<build_id>-...`），也等于 `docker images` 里的 tag。
三者不一致说明导入了旧镜像或镜像内有混配，按第 6 步回滚。

浏览器访问 `https://<NAS_IP>:5443/` 应看到登录页；登录页右下角「部署信息」可核对
前端 BUILD_ID 与后端是否一致。

---

## 第 5 步：账号初始化与改密

1. 打开 `https://<NAS_IP>:5443/` → 注册页；
2. 邀请码填 `AH_INVITE`（compose 里设置的那个）；
3. 第一个账号默认角色是 `dev`（服务端 `AH_INVITE_ROLE` 可覆盖，默认 `dev`）；
   管理员角色需要在库内调整（见下）；
4. 登录后右上角 → 个人设置 → 修改密码（`POST /api/v1/auth/password`）。

把首个账号提为管理员（谨慎，先备份）：

```bash
docker exec -it accepthub sh -lc 'sqlite3 /data/accepthub.db "select id,username,role from app_user;"'
# 如容器内没有 sqlite3 CLI，用后端自带接口/或把 db 拷出来用本机工具改
docker cp accepthub:/data/accepthub.db ./accepthub.db.bak    # 先备份
```

> 注意：不要直接 DELETE/重建生产库；角色调整属于数据修复，需先备份并留审计说明。

---

## 升级与回滚（每次都做）

**升级**（前后端必须同 BUILD_ID，DEP-B42）：

```bash
cd /volume1/docker/accepthub
sha256sum AcceptanceHub-1.0.0-<新build_id>-docker-image.tar.gz
docker load -i AcceptanceHub-1.0.0-<新build_id>-docker-image.tar.gz
export AH_IMAGE=accepthub:1.0.0-<新build_id>
docker compose -f docker-compose.yml up -d
curl -fsS http://127.0.0.1:8080/api/v1/health | grep -o '"build_id":"[^"]*"'
```

**回滚**：把 `AH_IMAGE` 换回旧 tag，`docker compose up -d` 即可（数据卷不动）。
数据库迁移是向前兼容的；若新版本改过表结构，回滚前先备份：

```bash
docker cp accepthub:/data/accepthub.db /volume1/docker/accepthub/backup-$(date +%Y%m%d-%H%M).db
```

**备份**：`docker exec` 停库不必要——SQLite WAL 模式下直接复制 `accepthub.db` 可能不一致，
推荐先 `docker stop accepthub`，复制 `/data` 整个目录，再 `docker start accepthub`。

---

## 常见问题

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| 容器 unhealthy，日志 `后端在 60s 内未就绪` | 数据目录不可写 / 迁移失败 | `docker logs accepthub`；确认 `/data` 权限；确认镜像内 `/app/db` 存在 |
| 5443 502 | 反代指错端口或容器未 healthy | 先 `curl 127.0.0.1:8080/api/v1/health`，再查 DSM 反代目的地 |
| 注册 403 `邀请码无效` | `AH_INVITE` 未设或与输入不一致 | 改 compose 环境变量后 `up -d` 重建容器 |
| health 的 build_id 与包名不一致 | 导入了旧镜像/多 tag 混用 | `docker images` 核对 tag，按升级/回滚流程重来 |
| 上传大文件 413 | 反代 `client_max_body_size` 太小 | 调到 64m 并 reload |
