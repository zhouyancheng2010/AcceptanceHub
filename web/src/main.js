/**
 * 应用入口 —— 首屏体积优化版。
 *
 * 基线（对比数据见 artifacts/shots/83-perf-bundle.png）：
 * 旧写法 `app.use(ElementPlus)` + `element-plus/dist/index.css` 会把
 * Element Plus 全量组件（tree / transfer / calendar / cascader / table-v2 …）、
 * 全部 293 个图标、全量样式打进首屏主包：
 *   index-*.js 1,285.84 kB（gzip 415.54 kB）、index-*.css 376.67 kB。
 *
 * 现在（离线环境不允许装 unplugin-* 依赖，所以手写按需注册）：
 *   1. 同步注册 —— 只保留「登录页 + 应用外壳」真正会立刻渲染的组件
 *      （<el-icon/button/tag/badge/avatar/alert/form/input/checkbox/select/popover/tooltip/dropdown>）；
 *   2. 懒注册 —— 表格 / 日期 / 上传 / 分页 / 标签页 / 抽屉 / 步骤条等只在懒加载 views 里出现的
 *      重组件，用 defineAsyncComponent 全局注册：第一次渲染到它们时才拉 chunk。
 *      （views 不能改，所以必须保持“全局注册”，但可以“延迟加载”）
 *   3. 所有 Element Plus 组件都走 `element-plus/es/components/<name>/index.mjs` 深层入口，
 *      绕开 `element-plus/es/index.mjs` 里 `makeInstaller([...全量组件])` 的副作用
 *      （只要 import 根入口，rollup 就无法 tree-shake，全量组件都会进包）；
 *   4. 样式按组件引入 `element-plus/es/components/<name>/style/css`；
 *      ElMessage / ElMessageBox / ElNotification / v-loading 的样式必须保留；
 *   5. 图标只注册实际用到的 56 个（模板里靠字符串名 / <component :is> 引用，必须全局注册）。
 *
 * views 里新增 <el-*> 或图标时，要同步补充下面的 SYNC / LAZY / EP_ICONS 清单；
 * dev 模式对图标有兜底并会 console.warn，生产不兜底（便于暴露漏注册）。
 */
import { createApp, createVNode, defineAsyncComponent, render } from 'vue'

// —— 同步组件：登录页 / 应用外壳首帧就会用到 ——
import ElAlert from 'element-plus/es/components/alert/index.mjs'
import ElAvatar from 'element-plus/es/components/avatar/index.mjs'
import ElBadge from 'element-plus/es/components/badge/index.mjs'
import ElButton from 'element-plus/es/components/button/index.mjs'
import ElCheckbox from 'element-plus/es/components/checkbox/index.mjs'
import ElDropdown from 'element-plus/es/components/dropdown/index.mjs'
import ElForm from 'element-plus/es/components/form/index.mjs'
import ElIcon from 'element-plus/es/components/icon/index.mjs'
import ElInput from 'element-plus/es/components/input/index.mjs'
import ElPopover from 'element-plus/es/components/popover/index.mjs'
import { ElOption, ElSelect } from 'element-plus/es/components/select/index.mjs'
import ElTag from 'element-plus/es/components/tag/index.mjs'
import ElTooltip from 'element-plus/es/components/tooltip/index.mjs'
// 指令 / 命令式 API / 语言包注入
import { ElLoading } from 'element-plus/es/components/loading/index.mjs'
import { ElMessage } from 'element-plus/es/components/message/index.mjs'
import { provideGlobalConfig } from 'element-plus/es/components/config-provider/index.mjs'
import zhCn from 'element-plus/es/locale/lang/zh-cn'

// 按需样式（CSS 体积小、且首屏避免 FOUC，统一在入口引入；JS 才是大头）
import 'element-plus/es/components/base/style/css'
import 'element-plus/es/components/icon/style/css'
import 'element-plus/es/components/button/style/css'
import 'element-plus/es/components/tag/style/css'
import 'element-plus/es/components/badge/style/css'
import 'element-plus/es/components/avatar/style/css'
import 'element-plus/es/components/alert/style/css'
import 'element-plus/es/components/result/style/css'
import 'element-plus/es/components/empty/style/css'
import 'element-plus/es/components/progress/style/css'
import 'element-plus/es/components/collapse/style/css'
import 'element-plus/es/components/collapse-item/style/css'
import 'element-plus/es/components/descriptions/style/css'
import 'element-plus/es/components/descriptions-item/style/css'
import 'element-plus/es/components/dialog/style/css'
import 'element-plus/es/components/drawer/style/css'
import 'element-plus/es/components/dropdown/style/css'
import 'element-plus/es/components/dropdown-menu/style/css'
import 'element-plus/es/components/dropdown-item/style/css'
import 'element-plus/es/components/popover/style/css'
import 'element-plus/es/components/tooltip/style/css'
import 'element-plus/es/components/timeline/style/css'
import 'element-plus/es/components/timeline-item/style/css'
import 'element-plus/es/components/form/style/css'
import 'element-plus/es/components/form-item/style/css'
import 'element-plus/es/components/input/style/css'
import 'element-plus/es/components/input-number/style/css'
import 'element-plus/es/components/select/style/css'
import 'element-plus/es/components/option/style/css'
import 'element-plus/es/components/checkbox/style/css'
import 'element-plus/es/components/checkbox-group/style/css'
import 'element-plus/es/components/radio-group/style/css'
import 'element-plus/es/components/radio-button/style/css'
import 'element-plus/es/components/switch/style/css'
import 'element-plus/es/components/slider/style/css'
import 'element-plus/es/components/date-picker/style/css'
import 'element-plus/es/components/upload/style/css'
import 'element-plus/es/components/table/style/css'
import 'element-plus/es/components/table-column/style/css'
import 'element-plus/es/components/pagination/style/css'
import 'element-plus/es/components/tabs/style/css'
import 'element-plus/es/components/tab-pane/style/css'
import 'element-plus/es/components/skeleton/style/css'
import 'element-plus/es/components/steps/style/css'
import 'element-plus/es/components/step/style/css'
import 'element-plus/es/components/loading/style/css'
import 'element-plus/es/components/message/style/css'
import 'element-plus/es/components/message-box/style/css'
import 'element-plus/es/components/notification/style/css'

import {
  // 模板中通过字符串 / <component :is> 引用的图标，全部需要全局注册
  AlarmClock,
  ArrowDown,
  ArrowUp,
  Bell,
  Box,
  Check,
  CircleCheck,
  CircleCheckFilled,
  Clock,
  Collection,
  Connection,
  DataBoard,
  Document,
  DocumentChecked,
  DocumentCopy,
  EditPen,
  Files,
  Flag,
  Fold,
  FolderAdd,
  FolderOpened,
  Grid,
  Hide,
  InfoFilled,
  Key,
  List,
  Loading,
  Lock,
  Memo,
  Monitor,
  Notebook,
  Odometer,
  Paperclip,
  Platform,
  Plus,
  Position,
  Promotion,
  QuestionFilled,
  Reading,
  Right,
  Search,
  Select,
  SetUp,
  Setting,
  Stamp,
  Star,
  StarFilled,
  Tickets,
  Upload,
  UploadFilled,
  User,
  UserFilled,
  VideoPlay,
  View,
  Warning,
  WarningFilled,
} from '@element-plus/icons-vue'

import './styles/theme.css'
import App from './App.vue'
import { BUILD_ID, compareBuild } from './utils/build-info'
import { apiBase } from './api/client' 
import router from './router'
import PerfSkeleton from './components/PerfSkeleton.vue'

// —— 1. 同步组件（首帧必须可用）——
const SYNC_COMPONENTS = {
  ElAlert,
  ElAvatar,
  ElBadge,
  ElButton,
  ElCheckbox,
  ElDropdown,
  ElForm,
  ElIcon,
  ElInput,
  ElOption,
  ElPopover,
  ElSelect,
  ElTag,
  ElTooltip,
}

// —— 2. 懒加载组件（只在懒加载 views / 交互后才出现）——
// 子组件（el-table-column、el-tab-pane、el-descriptions-item …）必须单独注册：
// 全局注册的是 async 包装器，不会执行组件自身的 install。
const EP_LAZY = {
  ElDialog: () => import('element-plus/es/components/dialog/index.mjs').then((m) => m.default),
  ElDrawer: () => import('element-plus/es/components/drawer/index.mjs').then((m) => m.default),
  ElTable: () => import('element-plus/es/components/table/index.mjs').then((m) => m.default),
  ElTableColumn: () => import('element-plus/es/components/table/index.mjs').then((m) => m.ElTableColumn),
  ElDatePicker: () => import('element-plus/es/components/date-picker/index.mjs').then((m) => m.default),
  ElUpload: () => import('element-plus/es/components/upload/index.mjs').then((m) => m.default),
  ElPagination: () => import('element-plus/es/components/pagination/index.mjs').then((m) => m.default),
  ElTabs: () => import('element-plus/es/components/tabs/index.mjs').then((m) => m.default),
  ElTabPane: () => import('element-plus/es/components/tabs/index.mjs').then((m) => m.ElTabPane),
  ElCollapse: () => import('element-plus/es/components/collapse/index.mjs').then((m) => m.default),
  ElCollapseItem: () => import('element-plus/es/components/collapse/index.mjs').then((m) => m.ElCollapseItem),
  ElDescriptions: () => import('element-plus/es/components/descriptions/index.mjs').then((m) => m.default),
  ElDescriptionsItem: () => import('element-plus/es/components/descriptions/index.mjs').then((m) => m.ElDescriptionsItem),
  ElSteps: () => import('element-plus/es/components/steps/index.mjs').then((m) => m.default),
  ElStep: () => import('element-plus/es/components/steps/index.mjs').then((m) => m.ElStep),
  ElTimeline: () => import('element-plus/es/components/timeline/index.mjs').then((m) => m.default),
  ElTimelineItem: () => import('element-plus/es/components/timeline/index.mjs').then((m) => m.ElTimelineItem),
  ElSlider: () => import('element-plus/es/components/slider/index.mjs').then((m) => m.default),
  ElSwitch: () => import('element-plus/es/components/switch/index.mjs').then((m) => m.default),
  ElInputNumber: () => import('element-plus/es/components/input-number/index.mjs').then((m) => m.default),
  ElRadio: () => import('element-plus/es/components/radio/index.mjs').then((m) => m.default),
  ElRadioGroup: () => import('element-plus/es/components/radio/index.mjs').then((m) => m.ElRadioGroup),
  ElRadioButton: () => import('element-plus/es/components/radio/index.mjs').then((m) => m.ElRadioButton),
  ElEmpty: () => import('element-plus/es/components/empty/index.mjs').then((m) => m.default),
  ElResult: () => import('element-plus/es/components/result/index.mjs').then((m) => m.default),
  ElProgress: () => import('element-plus/es/components/progress/index.mjs').then((m) => m.default),
  ElSkeleton: () => import('element-plus/es/components/skeleton/index.mjs').then((m) => m.default),
}

// —— 3. 图标清单（views 用字符串名引用，必须全局注册）——
const EP_ICONS = {
  AlarmClock,
  ArrowDown,
  ArrowUp,
  Bell,
  Box,
  Check,
  CircleCheck,
  CircleCheckFilled,
  Clock,
  Collection,
  Connection,
  DataBoard,
  Document,
  DocumentChecked,
  DocumentCopy,
  EditPen,
  Files,
  Flag,
  Fold,
  FolderAdd,
  FolderOpened,
  Grid,
  Hide,
  InfoFilled,
  Key,
  List,
  Loading,
  Lock,
  Memo,
  Monitor,
  Notebook,
  Odometer,
  Paperclip,
  Platform,
  Plus,
  Position,
  Promotion,
  QuestionFilled,
  Reading,
  Right,
  Search,
  Select,
  SetUp,
  Setting,
  Stamp,
  Star,
  StarFilled,
  Tickets,
  Upload,
  UploadFilled,
  User,
  UserFilled,
  VideoPlay,
  View,
  Warning,
  WarningFilled,
}

const app = createApp(App)

for (const [name, comp] of Object.entries(SYNC_COMPONENTS)) {
  if (!comp) continue
  if (typeof comp.install === 'function') app.use(comp)
  else app.component(name, comp)
}
for (const [name, loader] of Object.entries(EP_LAZY)) {
  app.component(
    name,
    defineAsyncComponent({ loader, delay: 200, timeout: 20000 }),
  )
}
for (const [name, icon] of Object.entries(EP_ICONS)) app.component(name, icon)
app.component('PerfSkeleton', PerfSkeleton)

// v-loading 指令（Dispatch / Tasks 在用）+ $loading 服务
app.use(ElLoading)

// zh-CN 语言包（等价于旧的 app.use(ElementPlus, { locale: zhCn })）
provideGlobalConfig({ locale: zhCn }, app)

// 全局兜底：渲染异常与未捕获的 Promise，都不允许白屏或永久转圈
app.config.errorHandler = (err, _inst, info) => {
  console.error('[render-error]', info, err)
  ElMessage.error('页面出错了：' + (err?.message || '未知错误'))
}
window.addEventListener('unhandledrejection', (e) => {
  console.error('[unhandled-rejection]', e.reason)
  ElMessage.error('操作失败：' + (e.reason?.message || '未知错误'))
  e.preventDefault()
})

// —— 4. 路由级骨架屏：懒加载 chunk 超过 300ms 时，用 PerfSkeleton 占位 ——
// 只改这里是允许的（views/router 不动）：全局 beforeEach 起 300ms 计时，到点还没切完
// 就挂一个整屏骨架；afterEach / onError / 8s 兜底都会撤掉，避免“永久转圈”。
const SKELETON_DELAY = 300
let skeletonHost = null
let skeletonTimer = 0

function showSkeleton() {
  try {
    if (!skeletonHost) {
      skeletonHost = document.createElement('div')
      skeletonHost.setAttribute('data-perf-skeleton', '')
      skeletonHost.setAttribute('aria-hidden', 'true')
      skeletonHost.style.cssText =
        'position:fixed;inset:0;z-index:3000;overflow:auto;padding:24px;' +
        'background:var(--ah-bg,#f5f7fb)'
      document.body.appendChild(skeletonHost)
      render(createVNode(PerfSkeleton, { rows: 6, type: 'page' }), skeletonHost)
    }
    skeletonHost.style.display = 'block'
  } catch (e) {
    console.warn('[perf-skeleton] 跳过骨架屏：', e?.message || e)
  }
}

function hideSkeleton() {
  window.clearTimeout(skeletonTimer)
  skeletonTimer = 0
  if (skeletonHost) skeletonHost.style.display = 'none'
}

router.beforeEach(() => {
  hideSkeleton()
  skeletonTimer = window.setTimeout(() => {
    showSkeleton()
    // 兜底：导航被中断（守卫返回 false）时不允许骨架屏常驻
    skeletonTimer = window.setTimeout(hideSkeleton, 8000)
  }, SKELETON_DELAY)
})
router.afterEach(hideSkeleton)
router.onError(hideSkeleton)


// ---- 构建配对闸门（DEP-B42）：前后端不是同一次构建时阻止进入 ----
// 只提示不阻断等于"知道坏了还让它跑"，契约一变就产生数据错乱。
async function checkBuildPairing() {
  let backendId = ''
  try {
    const ctrl = new AbortController()
    const timer = setTimeout(() => ctrl.abort(), 6000)
    const res = await fetch(apiBase() + '/health', { signal: ctrl.signal, credentials: 'include' })
    clearTimeout(timer)
    const body = await res.json().catch(() => ({}))
    backendId = (body && body.data && body.data.build_id) || ''
  } catch (e) {
    console.warn('[build-pairing] 健康检查失败，跳过配对校验：', e?.message || e)
    return true
  }
  const cmp = compareBuild(BUILD_ID, backendId, { devMode: import.meta.env.DEV })
  if (cmp.ok) {
    console.info('[build-pairing] 一致：', BUILD_ID)
    return true
  }
  console.error('[build-pairing]', cmp.reason, cmp)
  if (!cmp.blocked) {
    console.warn('[build-pairing] 仅提示：', cmp.reason)
    return true
  }
  showBuildBlock(cmp)
  return false
}

function showBuildBlock(cmp) {
  const host = document.getElementById('app') || document.body
  host.innerHTML = `
    <div style="min-height:100vh;display:flex;align-items:center;justify-content:center;background:#0f172a;padding:24px;font-family:system-ui,-apple-system,'Microsoft YaHei',sans-serif">
      <div style="max-width:640px;background:#fff;border-radius:14px;padding:28px 30px;box-shadow:0 20px 60px rgba(0,0,0,.35)">
        <div style="font-size:20px;font-weight:700;color:#b91c1c;margin-bottom:10px">版本不匹配：前后端不是同一次构建</div>
        <p style="color:#334155;line-height:1.7;margin:0 0 14px">
          为防数据错乱，系统已停止进入。请把<b>前后端整套</b>重新安装/部署，不要只更新其中一端。
        </p>
        <table style="width:100%;border-collapse:collapse;font-size:13px;color:#334155;margin-bottom:16px">
          <tr><td style="padding:6px 0;color:#64748b">前端构建</td><td style="padding:6px 0;font-family:ui-monospace,monospace">${cmp.frontend || '（未知）'}</td></tr>
          <tr><td style="padding:6px 0;color:#64748b">后端构建</td><td style="padding:6px 0;font-family:ui-monospace,monospace">${cmp.backend || '（未知）'}</td></tr>
        </table>
        <div style="font-size:12px;color:#64748b;line-height:1.7">
          自助排查：① 确认部署包是同一个版本（同一 BUILD_ID）；② 升级脚本是否整套替换；
          ③ 是否只替换了 dist 或只替换了后端二进制。
        </div>
        <button onclick="location.reload()" style="margin-top:18px;padding:9px 18px;border:0;border-radius:8px;background:#2563eb;color:#fff;font-size:14px;cursor:pointer">重新检查</button>
      </div>
    </div>`
}

app.use(router)

// 先比对构建 ID，不一致则阻断（不挂载应用）
checkBuildPairing().then((allow) => {
  if (allow) app.mount('#app')
})

// dev 兜底：并发改 views 时新增的图标自动补注册（生产环境不做，避免把全量图标打进包里）
if (import.meta.env.DEV) {
  import('@element-plus/icons-vue').then((all) => {
    const missing = Object.keys(all).filter((k) => !app.component(k))
    if (!missing.length) return
    for (const k of missing) app.component(k, all[k])
    console.warn('[icons] dev 兜底注册了未列入清单的图标：', missing.join(', '))
  })
}
