# VS Code 全栈配置 V1.0（本仓库已配好）

> 目标：**按一次 F5，同时调试 C++ 后端和 Vue 前端。**
> 这套配置已经在仓库里，你只需要装扩展，然后按 F5。

---

## 一、先装扩展（第一次打开会提示，点「安装所有推荐」）

| 扩展 | 作用 | 不装会怎样 |
|---|---|---|
| **C/C++**（ms-vscode.cpptools） | C++ 语法、调试 | 无法调后端 |
| **CMake Tools**（ms-vscode.cmake-tools） | 识别 `server/CMakeLists.txt`、编译 | 无法编译后端 |
| **Vue - Official**（Vue.volar） | `.vue` 模板提示、类型 | 前端没有补全 |
| **ESLint** | 实时检查 | 语法错误发现晚 |
| **Prettier** | 格式化 | 风格不统一 |
| **PowerShell** | 脚本高亮与调试 | 脚本难读 |
| **EditorConfig** | 统一换行/编码 | 中文乱码风险 |
| **Docker**（可选） | 看镜像/容器 | 只能命令行 |

仓库已提供 `.vscode/extensions.json`（推荐清单），打开项目时会提示安装。

---

## 二、一键全栈调试（配好的）

`.vscode/launch.json` 里已有三个配置 + 一个组合：

| 配置 | 类型 | 作用 |
|---|---|---|
| **全栈：一键调试（推荐）** | compound | **同时**启动下面两个 |
| 后端：C++ 调试（MSVC） | cppvsdbg | 启动 `accepthub-server.exe`，带参数与环境变量 |
| 前端：Chrome 附加 9222 | chrome attach | 连到带调试端口的 Chrome |
| 只启动前后端（不挂调试器） | node | 跑 `scripts/start-all.ps1`（只看不调） |

### 按 F5 之后会发生什么

```text
1 跑 preLaunchTask「dev: 构建后端」      → 编译 server/build/accepthub-server.exe
2 跑 preLaunchTask「dev: 起前端与浏览器」 → 起 Vite(5173) + Chrome(9222)，就绪后返回
3 启动后端进程（工作目录=仓库根，注入 AH_INVITE）
4 附加到 Chrome，加载 http://127.0.0.1:5173
```

于是你能：

- 在 `server/*.cpp` 里打断点 → 前端操作时**命中后端断点**
- 在 `web/src/**` 里打断点 → Chrome 里直接停（sourcemap 已配）
- 两边调用栈、变量都在同一个窗口

### 为什么这样绕了一圈（而不是直接 `launch` Chrome）

VS Code 自己启动 Chrome 调试，在**中文路径**或**已有 Chrome 实例**时经常报
`Could not attach to main target`。所以改成：

```text
PowerShell 启动 Chrome（带 --remote-debugging-port=9222 + 独立 profile）
→ VS Code 只做 attach
```

这是本机实测最稳的方式。

---

## 三、常用任务（Ctrl+Shift+P → Tasks: Run Task）

`.vscode/tasks.json` 里已配：

| 任务 | 等价命令 | 用途 |
|---|---|---|
| `dev: 构建后端` | `scripts/build-server.ps1` | 只编 C++ |
| `dev: 起前端与浏览器` | `scripts/dev-debug.ps1` | 起 Vite + Chrome(9222) |
| `dev: 一键启动前后端` | `scripts/start-all.ps1` | 全栈起（含构建检查） |
| `dev: 停止服务` | `scripts/dev-stop.ps1` | 释放 18124 / 5173 |
| `dev: 构建全部（同一 BUILD_ID）` | `scripts/build-all.ps1` | **出交付物前必跑** |
| `dev: 全量回归` | `scripts/regress-all.ps1` | 构建+端到端+审计+30 页冒烟 |
| `dev: 打包（五种产物）` | `scripts/pack-all.ps1` | 出 zip/exe/msi/tar |
| `dev: 门禁` | 三个检查脚本 | 提交前自检 |

`Ctrl+Shift+B` 默认执行「构建全部」。

---

## 四、`settings.json` 里做了什么（团队共享）

| 配置 | 值 | 为什么 |
|---|---|---|
| `files.encoding` | `utf8` | 中文不乱码 |
| `cmake.sourceDirectory` | `server` | CMakeLists 在子目录 |
| `cmake.generator` | `Ninja` | 与 `build-server.ps1` 一致 |
| `cmake.configureSettings.CMAKE_BUILD_TYPE` | `Release` | 与打包一致 |
| `C_Cpp.default.cppStandard` | `c++17` | 与 CMakeLists 一致 |
| `search.exclude` | `artifacts`、`server/build`、`third_party` | 搜索不被产物淹没 |
| `editor.formatOnSave` | `false` | 避免保存即改动（前端有自己的格式约定） |

> 个人偏好不要改这个文件（会被提交）；放到 VS Code 用户设置里。

---

## 五、五个常见坑（都在本仓库踩过）

| 现象 | 原因 | 处理 |
|---|---|---|
| F5 报 `Could not attach to main target` | 已有 Chrome 实例/中文 profile | 用本配置（PowerShell 起 Chrome + 独立 profile） |
| 后端起来就报「未找到 db/001_core.sql」 | 工作目录不对 | `launch.json` 已设 `cwd=${workspaceFolder}` |
| 端口 18124 被占用 | 上次实例没退 | 跑任务「dev: 停止服务」 |
| 构建报 `LNK1104` | exe 被运行中的进程锁住 | 先停服务再构建 |
| 前端提示「版本不匹配」 | 前后端 BUILD_ID 不同 | 用 `dev: 构建全部` 一次构建两端 |

---

## 六、一页速查

```text
装扩展         打开项目 → 弹窗「安装推荐扩展」
全栈调试       F5 → 选「全栈：一键调试（推荐）」
只调后端       F5 → 「后端：C++ 调试（MSVC）」
只调前端       Task「dev: 起前端与浏览器」+ 浏览器 F12
构建           Ctrl+Shift+B（= 构建全部，同一 BUILD_ID）
回归           Task「dev: 全量回归」
打包           Task「dev: 打包（五种产物）」
```

---

## 七、和 Visual Studio 的分工（诚实对照）

| 场景 | 建议 |
|---|---|
| 断点、单步、看变量、看调用栈 | 两者都行；**VS Code 对本项目够用** |
| 崩溃转储（dump）分析、并发死锁可视化、内存分配追踪 | **Visual Studio 更强** |
| 前端开发体验 | **VS Code 明显更好** |
| 全栈一键启动 | **VS Code（compound）更顺** |
| 出交付包 | 都别用 IDE，用 `scripts/build-all.ps1` + `pack-all.ps1` |

**结论**：日常全栈用 VS Code；需要深入排查 C++ 崩溃/性能时再开 Visual Studio。

---

## 八、实测数据与已知耗时（本机）

| 动作 | 实测耗时 | 说明 |
|---|---|---|
| `dev: 起前端与浏览器`（Vite 未跑） | **约 45–60 秒** | 首次 Vite 依赖预构建要 ~30 秒，之后热启动 2–3 秒 |
| 同上（Vite 已在跑） | **约 47 秒** | 主要是启动 Chrome + 等 CDP 就绪 |
| `dev: 构建后端`（增量） | 5–20 秒 | 改了 main.cpp 会久一些 |
| `dev: 构建全部` | 3–4 分钟 | 前后端一起 + BUILD_ID 校验 |

**所以按 F5 后要等约 1 分钟**才看到浏览器，不是卡住。
如果 9222 一直不通，脚本会自动清理残留 Chrome 并重试一次（本机实测有效）。

> 提示：先把前端起好（一次），再按 F5 只调后端，会快很多。
