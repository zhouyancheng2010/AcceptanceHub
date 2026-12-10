# AcceptanceHub Web 控制台（前端）

Vue 3 + Vite + Element Plus。白底、主色 `#2563EB`。**当前数据为演示数据**（`src/data/mock.js`），非真实验收结论。

## 一、环境

- Node.js ≥ 18（本机 26）
- `npm install`（已装可直接跳过）

## 二、VS Code 一键调试（推荐）

1. 用 VS Code 打开仓库根目录（不是 `web/`）；
2. 首次打开按提示安装推荐扩展（Vue - Official）；
3. 按 **F5**，选择：

```text
前端：Chrome 调试（Vite 自动启动）
```

它会自动执行 `web: dev` 任务（启动 Vite），再拉起 Chrome 并附上调试器。断点直接打在 `web/src/**` 的 `.vue` / `.js` 里。

其他可用配置：

| 配置 | 用途 |
|---|---|
| 前端：Edge 调试（Vite 自动启动） | 用 Edge 调试 |
| 前端：只启动开发服务器 | 不挂浏览器，只看终端 |
| 任务 web: build | 生产构建 |
| 任务 门禁：相对路径 / 标准基线 | 跑仓库门禁脚本 |

## 三、命令行

```powershell
cd web
npm run dev       # http://127.0.0.1:5173
npm run build     # 产物在 web/dist
npm run preview   # 预览生产构建
```

## 四、目录

```text
web/
  index.html           入口
  vite.config.js       别名 @ → src，固定 127.0.0.1:5173
  src/
    main.js            注册 Element Plus（中文语言包）与图标
    App.vue            外壳：左侧导航 + 顶部项目切换
    router/index.js    14 个页面（hash 路由）
    styles/theme.css   设计变量与表格/标签/报告样式
    data/mock.js       ★ 演示数据，也是后端契约草案
    views/             各页面
```

## 五、页面清单

| 路由 | 页面 | 对应设计文档 |
|---|---|---|
| `/dashboard` | 总览看板（KPI · 缺口分布 · 横切域 · 门禁灯） | 体检 / 可信度 |
| `/projects` | 项目与候选版本（含接入方式） | 三方协同 / 标准引擎 |
| `/matrix` | 能力矩阵（L0–L4 证据等级） | 体检 / 标准引擎 |
| `/findings` | 缺口账本（三段授权 · 证据包 · 状态流转） | 三方协同 |
| `/standards` | 标准包 · 条款检索 · 冲突 · 交付物清单 | 标准知识引擎 |
| `/binding` | 项目绑定与裁剪（角色视图 · 读取接口） | 标准引擎 §七 |
| `/gates` | 门禁 · 验收计划 · 生命周期 | 验收管理 |
| `/waivers` | 豁免（期限 · 双签 · 单人模式） | 验收管理 §五 |
| `/signatures` | 签字与快照（证据包哈希 · 可重放） | 验收管理 §六 |
| `/deliverables` | 五形态交付 · 交付现场检查 | 审计 R3 |
| `/submissions` | 三方提交 · 422 修正建议 · 协议 | 三方协同 §四 |
| `/audit` | 审计日志 · LLM 留痕 | 可信度 |
| `/report` | 一页纸报告（可打印/导出 PDF） | 可信度 §三 |
| `/settings` | 权限矩阵 · 单人模式 · 环境与成本 | 三方协同 / 四轴 |

## 六、接后端时改哪里

只有一处：把 `src/data/mock.js` 换成 API 客户端（保留导出名即可），或在 `src/api/` 加一层 `fetch` 封装并让页面改 import。

后端契约草案见 `docs/系统设计_三方协同与权限_V0.1.md`（提交协议、422 格式、证据包结构）。

## 七、注意

- 右上角与侧栏均有「演示数据」标记，**不要把本界面的截图当作验收证据**；
- 页面里的缺口来自真实事故复盘，但状态与数字是演示值；
- 构建产物 `web/dist` 已在 `.gitignore` 中。
