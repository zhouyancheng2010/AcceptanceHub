import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
import { fileURLToPath, URL } from 'node:url'

/**
 * Element Plus 根入口 shim。
 *
 * views/*.vue 里都是 `import { ElMessage } from 'element-plus'`（本次任务不允许改 views）。
 * 只要解析到 `element-plus` 根入口，就会执行 `defaults.mjs` 里的
 * `makeInstaller([...全量组件])`，rollup 无法 tree-shake —— 40+ 个用不到的组件
 * （tree / transfer / calendar / cascader / table-v2 / color-picker …）会整体进包
 * （实测 element-plus chunk 877 kB）。
 *
 * 这里把裸 `element-plus` 解析成一个虚拟模块，只转发 views 真正用到的 3 个命令式 API，
 * 其余组件一律由 main.js 走 `element-plus/es/components/<name>/index.mjs` 深层入口。
 * 以后再从 'element-plus' 根导入别的组件会直接报“未导出”，属于预期行为：
 * 请改为深层入口并在 main.js 注册。
 */
// ---- BUILD_ID：构建期注入，与后端 AH_BUILD_ID 取同一个 env（DEP-B42）----
// 本地 dev 若未设置，用 git 短哈希 + 启动时间，保证同一进程内前后端可比对。
import { execSync } from 'node:child_process'

function resolveBuildId() {
  if (process.env.VITE_BUILD_ID) return String(process.env.VITE_BUILD_ID)
  if (process.env.AH_BUILD_ID) return String(process.env.AH_BUILD_ID)
  let sha = 'nogit'
  try {
    sha = execSync('git rev-parse --short HEAD', { stdio: ['ignore', 'pipe', 'ignore'] }).toString().trim() || 'nogit'
  } catch { }
  const d = new Date()
  const pad = (n) => String(n).padStart(2, '0')
  const stamp = `${d.getFullYear()}${pad(d.getMonth() + 1)}${pad(d.getDate())}-${pad(d.getHours())}${pad(d.getMinutes())}`
  return `${sha}-${stamp}`
}

const BUILD_ID = resolveBuildId()

const EP_SHIM_ID = 'virtual:acceptancehub-element-plus-shim'
const EP_SHIM_RESOLVED = '\0' + EP_SHIM_ID

function elementPlusEntryShim() {
  return {
    name: 'acceptancehub:element-plus-entry-shim',
    enforce: 'pre',
    resolveId(id) {
      if (id === 'element-plus' || id === EP_SHIM_ID) return EP_SHIM_RESOLVED
      return null
    },
    load(id) {
      if (id !== EP_SHIM_RESOLVED) return null
      return [
        '// 由 vite.config.js 生成：element-plus 根入口按需转发（禁止再引全量 barrel）',
        "export { ElMessage } from 'element-plus/es/components/message/index.mjs'",
        "export { ElMessageBox } from 'element-plus/es/components/message-box/index.mjs'",
        "export { ElNotification } from 'element-plus/es/components/notification/index.mjs'",
      ].join('\n')
    },
  }
}

/**
 * 分包策略（性能基线见 artifacts/shots/83-perf-bundle.png）：
 *   只把「全站共用、且一定首屏要用」的 vue 生态 / 图标 / echarts 拆成独立 chunk；
 *   Element Plus 不在这里硬指定 —— main.js 里同步注册的组件会被 rollup 收进入口 chunk，
 *   defineAsyncComponent 懒注册的重组件（table / date-picker / upload …）会自然拆成
 *   “用到才加载”的独立 chunk。若把 element-plus 整体塞进 manualChunks，
 *   懒加载组件会被强行并回静态 chunk，首屏又变回去了。
 */
function manualChunks(id) {
  if (!id.includes('node_modules')) return
  const p = id.replace(/\\/g, '/')
  // echarts 目前未使用，保留规则以便后续接图表时不污染主包
  if (p.includes('echarts') || p.includes('zrender')) return 'echarts'
  if (p.includes('@element-plus/icons-vue')) return 'icons'
  if (/node_modules\/(vue|@vue|vue-router)\//.test(p)) return 'vue-vendor'
}

export default defineConfig({
  plugins: [vue(), elementPlusEntryShim()],
  define: {
    __BUILD_ID__: JSON.stringify(BUILD_ID),
  },
  resolve: {
    alias: {
      '@': fileURLToPath(new URL('./src', import.meta.url)),
    },
  },
  build: {
    target: 'es2018',
    // 组件级样式已按需引入，css 仍按 chunk 拆分，避免首屏拉全量样式
    cssCodeSplit: true,
    rollupOptions: {
      output: {
        manualChunks,
      },
    },
  },
  server: {
    host: '127.0.0.1',
    port: 5173,
    strictPort: true,
    // 后端（C++ 服务）起来后，/api 自动转发；未起来时会 404 → 前端回退本机模式并提示
    proxy: {
      '/api': {
        target: process.env.VITE_API_TARGET || 'http://127.0.0.1:18124',
        changeOrigin: true,
      },
    },
    // 该磁盘上原生 fs.watch 会对编辑器临时文件报 EBUSY 并让 dev server 整个退出，
    // 因此改用轮询并忽略临时文件（~RF*.TMP、*.tmp、swap 等）
    watch: {
      usePolling: true,
      interval: 400,
      ignored: [
        '**/node_modules/**',
        '**/dist/**',
        '**/.git/**',
        '**/*.TMP',
        '**/*.tmp',
        '**/*~RF*',
        '**/*.swp',
        '**/*.bak',
      ],
    },
  },
})
