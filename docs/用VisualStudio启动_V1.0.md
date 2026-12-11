# 用 Visual Studio 启动与编译本仓库 V1.0

> 结论先说：**Visual Studio 只用来编译/调试 C++ 后端；前端用终端跑 `npm run start`。**
> 不要按 F5 去启动整个项目——VS 的默认启动项会去找 `package.json` 的 `start` 脚本，跑错了对象。
> 你那句报错 `Could not create start command from package.json` 就是这么来的。

---

## 一、为什么会报那个错

Visual Studio 打开文件夹（Open Folder）后，如果目录里有 `web/package.json`，
它会把「前端」当成一个可启动项目，按 F5 时去找 `start` 脚本。
我们原来只有 `dev` / `build` / `preview`，没有 `start`，于是启动失败。

**已经处理**：`web/package.json` 现在有 `"start": "vite --host 127.0.0.1 --port 5173"`。
但即使如此，**也不建议用 VS 的 F5 同时起前后端**——理由见第四节。

---

## 二、后端（C++）：在 VS 里编译与调试

### 方式 A：打开 CMake 项目（推荐）

1. VS 菜单：**文件 → 打开 → CMake**
2. 选 `server/CMakeLists.txt`
3. VS 会用 `server/CMakePresets.json`（已提供）自动配置 `windows-msvc` Release
4. 上方工具栏选「生成项」= `accepthub-server`，点 **生成 → 生成全部**
5. 产物：`server/build/accepthub-server.exe`

### 方式 B：打开文件夹（Open Folder）

1. **文件 → 打开 → 文件夹** → 选仓库根目录
2. VS 会提示找到 CMake；若没识别，点「项目 → 配置 AcceptanceHub」并指向 `server/CMakeLists.txt`
3. 生成同上

### 调试时必设三项（否则会报「找不到 db/001_core.sql」）

「调试 → 调试属性」或 `launch.vs.json`：

| 项 | 值 |
|---|---|
| 可执行文件 | `server\build\accepthub-server.exe` |
| 命令参数 | `--db artifacts/dev/accepthub.db --host 127.0.0.1 --port 18124` |
| 工作目录 | **仓库根目录**（不是 server/） |

原因：服务启动时按工作目录找 `db/*.sql` 做迁移；工作目录错了就找不到。

> 也可以直接用脚本：`.\scripts\build-server.ps1`（等价于 VS 生成；CI/命令行更稳）

---

## 三、前端（Vue）：用终端，不用 VS 启动

在仓库根打开终端：

```powershell
cd web
npm install          # 首次
npm run start        # = vite --host 127.0.0.1 --port 5173
```

然后浏览器打开 `http://127.0.0.1:5173`。

前端需要知道后端地址（默认已代理到 18124）：

```powershell
$env:VITE_API_TARGET = "http://127.0.0.1:18124"
npm run start
```

---

## 四、为什么不建议用 VS 的 F5 起全栈

1. **VS 的启动项是单个进程**：它不会先起后端再起前端，也不会等后端就绪；
2. **构建一致性**：VS 的 CMake 构建不会注入 `AH_BUILD_ID`/`VITE_BUILD_ID`，
   而系统有「前后端必须同一次构建」的闸门（DEP-B42），
   用 VS 单独构建时两端 ID 会对不上（开发模式下只警告，但会让人误以为有问题）；
3. **端口与进程管理**：前端被 VS 拉起后，端口占用、残留进程都更难排查。

**推荐组合**：

```text
后端：VS 里编译 + 调试（只调后端时）
全栈：.\scripts\start-all.ps1（自动构建 + 起后端 + 起前端 + 开浏览器）
一键：VS Code 按 F5（配置为 attach 到 9222，见 .vscode/launch.json）
```

---

## 五、常见问题

| 现象 | 原因 | 处理 |
|---|---|---|
| `Could not create start command from package.json` | VS 把前端当启动项，且没有 `start` 脚本 | 已补 `start`；但仍建议按第二节的方式启动后端 |
| 启动后报「未找到 db/001_core.sql」 | 工作目录不是仓库根 | 调试属性里把工作目录设为仓库根 |
| 端口 18124 被占用 | 已有实例在跑 | 先 `.\scripts\dev-stop.ps1`，或换 `--port` |
| 构建报 `LNK1104: 无法打开 accepthub-server.exe` | 正在运行的实例锁住了 exe | 先停进程再生成 |
| 前端页面提示「版本不匹配」 | 前端与后端 BUILD_ID 不同（生产构建才会阻断） | 用 `.\scripts\build-all.ps1` 一次构建两端 |
| VS 里看不到 CMake 目标 | 没识别到 CMakeLists | 用「文件 → 打开 → CMake」直接选 `server/CMakeLists.txt` |

---

## 六、一页速查

```text
只调后端       VS 打开 server/CMakeLists.txt → 生成 → 参数/工作目录按第二节
只调前端       cd web && npm run start
全栈启动       .\scripts\start-all.ps1
全量构建       .\scripts\build-all.ps1   （前后端同一 BUILD_ID）
停服务         .\scripts\dev-stop.ps1
```

---

## 七、VS 里的「一键启动」（已配好）

VS 没有 PyCharm 那种「Run 一个配置就跑起整个技术栈」的复合运行，
但用 **任务（tasks.vs.json）** 可以做到几乎一样：**视图 → 其他窗口 → 任务运行程序**，
右键任务 → 运行。

已提供 6 个任务（`tasks.vs.json`，仓库根）：

| 任务 | 等价命令 | 用途 |
|---|---|---|
| **一键启动前后端** | `scripts/start-all.ps1` | 构建检查 + 起后端 + 起前端 + 开浏览器 |
| 构建全部（前后端同一 BUILD_ID） | `scripts/build-all.ps1` | 出交付物前必跑 |
| 只构建后端 | `scripts/build-server.ps1` | 日常 C++ 编译 |
| 停止服务 | `scripts/dev-stop.ps1` | 释放 18124 / 5173 |
| 跑全量回归 | `scripts/regress-all.ps1` | 回归（构建+端到端+审计+冒烟） |
| 前端 dev（在 web 目录） | `npm run start` | 只调前端时用 |

调试配置在 `launch.vs.json`（仓库根）：

| 配置 | 说明 |
|---|---|
| 后端：调试（含参数与工作目录） | 自动带 `--db/--host/--port`，工作目录=仓库根，注入 `AH_INVITE` |
| 后端：只打印构建信息 | `--build-info`，快速确认 BUILD_ID |

> 为什么 VS 不能像 PyCharm 那样"一键跑全栈"：VS 的启动项是**单进程调试目标**，
> 而本项目是「C++ 服务进程 + 前端 dev server」两个进程。
> 想一键，只能靠任务/脚本去拉起（上面就是这么做的）。

## 八、VS 能编译前端吗？

**能，但不推荐当主力。**

- 前提：安装 VS Installer 里的 **「Node.js 开发」工作负载**（含 Node/npm 支持）。
- 装好后，VS 的**任务运行程序（Task Runner Explorer）**能识别 `web/package.json` 的 scripts，
  可以双击 `build` / `start` 执行，也能看输出。
- 局限：没有 Volar（Vue 单文件组件的类型/模板提示）、没有 ESLint 实时提示、
  没有 Vite HMR 的调试集成；前端体验明显不如 VS Code。

**建议**：前端仍在 VS Code 或终端里做；VS 只负责 C++。
