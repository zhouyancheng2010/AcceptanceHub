# VS Code 里怎么构建与编译 V1.0（本仓库实测）

> 一句话：**日常用「Ctrl+Shift+B 一键构建」；要看编译错误/单文件编译再用 CMake Tools 面板。**
> 两条路都走同一份 `server/CMakeLists.txt`，产物都是 `server/build/accepthub-server.exe`。

---

## 一、先确认装了这两个扩展

| 扩展 | 为什么必须 |
|---|---|
| **C/C++**（ms-vscode.cpptools） | 语法提示、断点调试 |
| **CMake Tools**（ms-vscode.cmake-tools） | 读取 `CMakeLists.txt`、生成/编译、选工具链 |

装法：打开项目 → 右下角弹「推荐扩展」→ 安装；或 `Ctrl+Shift+X` 搜索安装。
仓库已提供 `.vscode/extensions.json`，VS Code 会自动推荐这 9 个。

---

## 二、路线 A：一键构建（推荐，最稳）

### 2.1 快捷键

```text
Ctrl + Shift + B          → 执行默认构建任务「dev: 构建全部（同一 BUILD_ID）」
```

这条会跑 `scripts/build-all.ps1`：**同时构建后端与前端，并让两端 BUILD_ID 一致**（这是出交付物必须的）。

### 2.2 只构建后端（日常改 C++）

```text
Ctrl + Shift + P  →  输入 "Tasks: Run Task"  →  选「dev: 构建后端」
```

等价于 `scripts/build-server.ps1`，它会：

1. 用 `vswhere` 找到 Visual Studio 的 MSVC
2. 导入 vcvars 环境
3. 用 Ninja 增量编译到 `server/build/`
4. 输出 exe 体积与 BUILD_ID

### 2.3 只构建前端

```text
Ctrl + Shift + P → Tasks: Run Task → 「dev: 打包（五种产物）」中的前端步骤
或终端：cd web && npm run build
```

### 2.4 全部任务清单

`Ctrl+Shift+P → Tasks: Run Task` 里能看到：

| 任务 | 干什么 |
|---|---|
| `dev: 构建后端` | 只编 C++ |
| `dev: 构建全部（同一 BUILD_ID）` | 前后端一起（**默认 Ctrl+Shift+B**） |
| `dev: 起前端与浏览器` | Vite 5173 + Chrome 9222 |
| `dev: 一键启动前后端` | 构建检查 + 起后端 + 起前端 + 开浏览器 |
| `dev: 停止服务` | 释放端口 |
| `dev: 全量回归` | 构建 + 端到端 + 审计 + 30 页冒烟 |
| `dev: 打包（五种产物）` | zip/exe/msi/tar |
| `dev: 门禁` | 三个静态检查 |

---

## 三、路线 B：CMake Tools 图形化（看编译错误更直观）

### 3.1 第一次要先“选 Kit”

1. `Ctrl+Shift+P` → **CMake: Select a Kit**
2. 选 **Visual Studio Community 2026 - amd64**（或你机器上的 VS 版本）
   - 这一步决定用哪个编译器；不选就无法配置
3. `Ctrl+Shift+P` → **CMake: Configure**
   - 仓库 `settings.json` 已指定：源码目录 `server/`、生成器 `Ninja`、构建目录 `server/build`、`CMAKE_BUILD_TYPE=Release`
4. `Ctrl+Shift+P` → **CMake: Build**（或点状态栏的 **Build** 按钮）
   - 产物：`server/build/accepthub-server.exe`

### 3.2 状态栏按钮

VS Code 底部状态栏（装了 CMake Tools 后）会出现：

```text
[Kit: VS 2026 amd64]  [Build: Release]  [⚙ Configure]  [🔨 Build]  [▷ Run]  [🐞 Debug]
```

点 **Build** 就编译；点 **Debug** 会用 CMake Tools 的调试（注意：它不带我们的 `--db/--port` 参数，
真正调试请用 F5 的「后端：C++ 调试（MSVC）」，那里参数已配好）。

### 3.3 想单文件编译试试

CMake 项目不建议手动 `cl` 单文件（依赖多、宏多）。如果只想看语法错误，
C/C++ 扩展会实时标红；保存后 CMake Tools 增量编译也能很快给出错误列表。

---

## 四、编译产物在哪、怎么验证

| 项 | 位置 |
|---|---|
| 后端 exe | `server/build/accepthub-server.exe` |
| 前端产物 | `web/dist/` |
| 构建记录 | `artifacts/build/build.json`（含 BUILD_ID 与两端 SHA256） |

验证命令（终端）：

```powershell
.\server\build\accepthub-server.exe --build-info
# {"version":"1.0.0","build_id":"..."}
```

---

## 五、常见报错与处理

| 报错 | 原因 | 处理 |
|---|---|---|
| `CMake Tools: no kit selected` | 没选编译器 | CMake: Select a Kit → 选 VS 2026 amd64 |
| `ninja: command not found` | PATH 里没有 ninja | 用任务「dev: 构建后端」（它会用 VS 自带的 ninja）；或在设置里把 `cmake.generator` 改成 `Visual Studio 17 2022` |
| `CMake Error: could not find CMAKE_CXX_COMPILER` | Kit 没选对/VS 未装 C++ 工作负载 | 打开 VS Installer 勾「使用 C++ 的桌面开发」 |
| `error LNK1104: 无法打开 accepthub-server.exe` | 有实例在跑，锁住了 exe | 跑任务「dev: 停止服务」再构建 |
| `未找到 db/001_core.sql` | 运行目录不对 | F5 用已配好的 `cwd=仓库根` |
| 构建产物 `build_id` 是 `dev-local` | 用了 CMake Tools 直接构建（不注入 BUILD_ID） | **出交付物必须用 `dev: 构建全部`**，它注入统一 BUILD_ID |

> 最后一条很重要：CMake Tools 的构建**不注入 `AH_BUILD_ID`/`VITE_BUILD_ID`**，
> 只有 `scripts/build-all.ps1` 会注入。日常调试无所谓，**出包前必须用它**。

---

## 六、一页速查

```text
装扩展        Ctrl+Shift+X → 装 C/C++ 与 CMake Tools（或用推荐扩展弹窗）
一键构建      Ctrl+Shift+B                （= 构建全部，同一 BUILD_ID）
只编后端      Tasks: Run Task → dev: 构建后端
只编前端      cd web && npm run build
图形化构建    CMake: Select a Kit → CMake: Configure → CMake: Build
调试全栈      F5 → 全栈：一键调试（推荐）
看构建记录    artifacts/build/build.json
```
