<template>
  <a class="skip-link" href="#main">跳到主内容</a>
  <div v-if="!$route.meta.public" class="ah-layout">
    <aside class="ah-aside" :class="{ open: mobileNav }">
      <div class="ah-brand">
        <span class="nav-close" @click="mobileNav = false" aria-label="关闭导航">×</span>
        <span class="dot"></span>
        <b>AcceptanceHub</b>
        <small>v0.1</small>
      </div>

      <nav class="ah-nav">
        <template v-for="group in nav" :key="group.title">
          <div class="grp">{{ group.title }}</div>
          <router-link
            v-for="item in group.items"
            :key="item.path"
            :to="item.path"
            :class="{ on: $route.path === item.path }"
          >
            <el-icon><component :is="item.icon" /></el-icon>
            <span>{{ item.label }}</span>
            <el-badge
              v-if="item.badge"
              class="badge"
              :value="item.badge"
              :type="item.badgeType || 'danger'"
            />
          </router-link>
        </template>
      </nav>

      <div style="padding: 10px 14px; border-top: 1px solid var(--ah-border)">
        <div class="hint">
          <div class="row">
            <el-tag size="small" type="info" effect="plain">单人模式</el-tag>
            <span class="spacer"></span>
            <el-tag size="small" type="warning" effect="plain">演示数据</el-tag>
          </div>
          <div style="margin-top: 6px">豁免双签 → 延迟复核（24h）</div>
        </div>
      </div>
    </aside>

    <div v-if="mobileNav" class="nav-mask" @click="mobileNav = false"></div>

    <div class="ah-main">
      <header class="ah-head">
        <span class="nav-burger" @click="mobileNav = true" aria-label="打开导航">
          <el-icon :size="18"><Fold /></el-icon>
        </span>
        <span class="title">{{ $route.meta.title }}</span>
        <el-tag v-if="current" class="hide-sm" size="small" effect="plain">{{ current.name }}</el-tag>
        <el-tag v-if="current" class="hide-sm" size="small" type="info" effect="plain">候选 {{ current.candidate }}</el-tag>
        <el-tag v-if="current && current.blocking" class="p0-chip" size="small" type="danger" effect="dark" round>P0 未清零</el-tag>

        <div class="right">
          <el-popover placement="bottom-end" :width="360" trigger="click">
            <template #reference>
              <span class="bell-btn" title="消息通知">
                <el-badge :value="unread" :hidden="!unread" :max="99">
                  <el-icon :size="18"><Bell /></el-icon>
                </el-badge>
              </span>
            </template>
            <div class="bell-head">
              <b>消息通知</b>
              <span class="spacer"></span>
              <el-button size="small" text @click="markAllRead">全部已读</el-button>
              <el-button size="small" text @click="$router.push('/notifications')">查看全部</el-button>
            </div>
            <div v-if="!app.notifications.length" class="hint" style="padding: 12px">暂无消息</div>
            <div v-for="n in app.notifications.slice(0, 5)" :key="n.id" class="bell-item" @click="openNotice(n)">
              <span class="dot" :class="'d-' + n.type"></span>
              <div style="min-width: 0">
                <div class="t" :class="{ unread: !n.read }">{{ n.title }}</div>
                <div class="d">{{ n.detail }}</div>
              </div>
              <span class="at">{{ n.at.slice(5) }}</span>
            </div>
          </el-popover>

          <span class="hint">演示数据，非真实验收结论</span>
          <el-select v-model="project" size="small" style="width: 210px">
            <el-option v-for="p in projects" :key="p.id" :label="p.name" :value="p.id" />
          </el-select>
          <el-tooltip :content="isFav ? '取消收藏本页' : '收藏本页'" placement="bottom">
            <span class="icon-btn" @click="toggleFav">
              <el-icon :size="17"><component :is="isFav ? 'StarFilled' : 'Star'" /></el-icon>
            </span>
          </el-tooltip>

          <el-popover placement="bottom-end" :width="280" trigger="click">
            <template #reference>
              <span class="icon-btn" title="最近访问 / 收藏">
                <el-icon :size="17"><Clock /></el-icon>
              </span>
            </template>
            <div class="pop-sec">
              <div class="pop-h">收藏（{{ prefs.favorites.length }}）</div>
              <div v-if="!prefs.favorites.length" class="pop-empty">点顶栏星标收藏当前页</div>
              <div v-for="f in prefs.favorites" :key="f.path" class="pop-item" @click="go(f.path)">
                <el-icon><StarFilled /></el-icon><span>{{ f.label }}</span>
              </div>
            </div>
            <div class="pop-sec">
              <div class="pop-h">最近访问</div>
              <div v-if="!prefs.recents.length" class="pop-empty">还没有记录</div>
              <div v-for="r in prefs.recents" :key="r.path" class="pop-item" @click="go(r.path)">
                <el-icon><Right /></el-icon><span>{{ r.label }}</span>
              </div>
            </div>
            <div class="pop-sec">
              <div class="pop-item" @click="helpDlg = true"><el-icon><QuestionFilled /></el-icon><span>快捷键（?）</span></div>
              <div class="pop-item" @click="cmdOpen = true"><el-icon><Search /></el-icon><span>命令面板（Ctrl/⌘ + K）</span></div>
            </div>
          </el-popover>

          <el-select
            v-if="isAdminUser"
            v-model="app.previewRole"
            size="small" style="width: 150px" placeholder="以角色预览"
            @change="onPreviewChange"
          >
            <el-option label="真实身份（管理员）" value="" />
            <el-option label="开发" value="dev" />
            <el-option label="白盒" value="wb" />
            <el-option label="黑盒" value="bb" />
            <el-option label="验收方" value="qs" />
            <el-option label="甲方（只读）" value="client" />
          </el-select>

          <el-tooltip :content="'闲置 30 分钟自动登出，剩余 ' + idleText" placement="bottom">
            <el-tag size="small" type="info" effect="plain">
              <el-icon><Clock /></el-icon>&nbsp;{{ idleText }}
            </el-tag>
          </el-tooltip>
          <el-dropdown trigger="click" @command="onUserCmd">
            <span class="row" style="cursor: pointer">
              <el-avatar :size="26" style="background: #2563eb">{{ userInitial }}</el-avatar>
              <span style="font-size: 13px">{{ userName }}</span>
              <el-tag size="small" effect="plain">{{ roleText }}</el-tag>
            </span>
            <template #dropdown>
              <el-dropdown-menu>
                <el-dropdown-item command="role" disabled>角色：{{ roleText }}</el-dropdown-item>
                <el-dropdown-item command="codes">
                  显示技术编码：{{ app.showCodes ? '开' : '关' }}
                </el-dropdown-item>
                <el-dropdown-item command="glossary">术语与编码对照</el-dropdown-item>
                <el-dropdown-item command="logout" divided>退出登录</el-dropdown-item>
              </el-dropdown-menu>
            </template>
          </el-dropdown>
        </div>
      </header>

      <main id="main" class="ah-body">
        <el-alert
          v-if="isPreviewing"
          type="warning" :closable="false" show-icon style="margin-bottom: 12px"
          :title="'预览模式：当前以「' + previewRoleName + '」查看，写操作已按该角色限制'"
        >
          <template #default>
            <span>你的真实身份仍是管理员，退出预览即恢复全部权限。</span>
            <el-button size="small" text type="primary" style="margin-left: 8px" @click="exitPreview">退出预览</el-button>
          </template>
        </el-alert>
        <el-alert
          v-if="isClient"
          type="warning" :closable="false" show-icon style="margin-bottom: 12px"
          title="甲方只读视图：仅可查看与导出，不能修改任何记录"
          description="如需变更，请通过整改通知单或验收意见反馈给乙方。"
        />
        <el-alert
          v-if="!hasData"
          type="info" :closable="false" show-icon style="margin-bottom: 12px"
          title="该项目尚未接入体检：以下为演示数据（仅 EngRise 有数据）"
          description="接入流程：登记项目 → 选择标准包 → 冻结候选版本 → 派单 → 执行。未接入时不应出现任何“通过”结论。"
        />
        <router-view :project="project" />
      </main>
    </div>
  </div>

  <router-view v-else />

  <el-dialog v-model="cmdOpen" title="命令面板" width="520px" @opened="focusCmd">
    <el-input ref="cmdInput" v-model="cmdKw" size="large" placeholder="输入页面名或路径，回车跳转" @keyup.enter="runCmd" clearable>
      <template #prefix><el-icon><Search /></el-icon></template>
    </el-input>
    <div class="cmd-list">
      <div v-for="(c, i) in cmdList" :key="c.path" class="cmd-item" :class="{ on: i === cmdIdx }" @click="go(c.path); cmdOpen = false">
        <span>{{ c.label }}</span><span class="muted mono">{{ c.path }}</span>
      </div>
    </div>
  </el-dialog>

  <el-dialog v-model="helpDlg" title="快捷键" width="460px">
    <div v-for="k in SHORTCUTS" :key="k.keys" class="row" style="padding: 6px 0; border-bottom: 1px dashed #eef1f6">
      <span class="mono" style="min-width: 130px">{{ k.keys }}</span>
      <span class="hint">{{ k.desc }}</span>
    </div>
    <div class="hint" style="margin-top: 10px">在输入框内不会触发单键快捷键。</div>
  </el-dialog>

  <el-dialog v-model="mustChange" title="首次登录：请修改初始密码" width="440px" :close-on-click-modal="false" :show-close="false">
    <el-alert type="warning" :closable="false" show-icon style="margin-bottom: 12px"
      title="新注册账号首次登录必须改密，否则初始密码可能被他人使用。" />
    <el-form label-position="top">
      <el-form-item label="当前密码"><el-input v-model="pwdForm.old" type="password" show-password /></el-form-item>
      <el-form-item label="新密码"><el-input v-model="pwdForm.p1" type="password" show-password placeholder="至少 8 位，含字母与数字" /></el-form-item>
      <el-form-item label="确认新密码"><el-input v-model="pwdForm.p2" type="password" show-password /></el-form-item>
    </el-form>
    <el-alert v-if="pwdForm.msg" :title="pwdForm.msg" type="error" :closable="false" show-icon />
    <template #footer>
      <el-button size="small" @click="mustChange = false">稍后</el-button>
      <el-button type="primary" size="small" @click="submitPwdChange">确认修改</el-button>
    </template>
  </el-dialog>
</template>

<script setup>
import { computed, onMounted, onUnmounted, reactive, ref, watch } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { findings, projects } from '@/data/mock'
import { app, effectiveRole, isClient, isPreviewing, logAudit, markAllRead, unread } from '@/stores/app'
import { SHORTCUTS, prefs, pushRecent, toggleFavorite, isFavorite } from '@/stores/prefs'
import { useRoute } from 'vue-router'
import { ROLE_OPTIONS } from '@/auth/session'
import { IDLE_MINUTES, bindActivity, changePassword, initAuth, logout, session, startIdleWatch } from '@/auth/session'
import { tasks } from '@/data/tasks'

const router = useRouter()
const route = useRoute()
const cmdOpen = ref(false)
const mobileNav = ref(false)
const cmdKw = ref('')
const cmdIdx = ref(0)
const cmdInput = ref()
const helpDlg = ref(false)
const isFav = computed(() => isFavorite(route.path))
const project = ref('ENG')
const userName = computed(() => session.user?.name || '')
const roleText = computed(() => session.user?.roleName || '')
const userInitial = computed(() => (userName.value || '?').slice(0, 1))
const isAdminUser = computed(() => session.user?.role === 'admin')
const previewRoleName = computed(
  () => ROLE_OPTIONS.find((r) => r.value === effectiveRole.value)?.label || effectiveRole.value,
)

function onPreviewChange(v) {
  if (v) ElMessage.info(`已切换到「${previewRoleName.value}」预览`)
  else ElMessage.success('已退出预览，恢复管理员权限')
}

function exitPreview() {
  app.previewRole = ''
  ElMessage.success('已退出预览')
}

const idleText = computed(() => {
  const s = session.idleLeft || 0
  return String(Math.floor(s / 60)).padStart(2, '0') + ':' + String(s % 60).padStart(2, '0')
})

function openNotice(n) {
  n.read = true
  if (n.to) router.push(n.to)
}

function onUserCmd(cmd) {
  if (cmd === 'codes') {
    app.showCodes = !app.showCodes
    ElMessage.info('技术编码已' + (app.showCodes ? '显示' : '隐藏'))
    return
  }
  if (cmd === 'glossary') {
    router.push('/glossary')
    return
  }
  if (cmd === 'logout') {
    logAudit('退出登录', session.user?.username || '', '')
    logout()
    ElMessage.info('已退出登录')
    router.replace('/login')
  }
}

const mustChange = ref(false)
const pwdForm = reactive({ old: '', p1: '', p2: '', msg: '' })
watch(
  () => session.user?.firstLogin,
  (v) => { mustChange.value = !!v },
  { immediate: true },
)
async function submitPwdChange() {
  const r = await changePassword(pwdForm.old, pwdForm.p1, pwdForm.p2)
  if (!r.ok) { pwdForm.msg = r.message; return }
  mustChange.value = false
  pwdForm.old = pwdForm.p1 = pwdForm.p2 = pwdForm.msg = ''
  ElMessage.success('密码已更新（演示）')
}

initAuth()
// 记录最近访问（按导航标题）
watch(
  () => route.path,
  (p) => {
    mobileNav.value = false
    if (route.meta?.public) return
    pushRecent(p, route.meta?.title || p)
  },
  { immediate: true },
)

// 命令面板数据
const allPages = computed(() => {
  const out = []
  for (const g of nav.value) for (const it of g.items) out.push({ path: it.path, label: it.label, group: g.title })
  return out
})
const cmdList = computed(() => {
  const kw = cmdKw.value.trim().toLowerCase()
  const list = kw ? allPages.value.filter((c) => (c.label + c.path).toLowerCase().includes(kw)) : allPages.value
  return list.slice(0, 12)
})

function focusCmd() {
  setTimeout(() => cmdInput.value?.focus(), 50)
}

function runCmd() {
  const c = cmdList.value[cmdIdx.value] || cmdList.value[0]
  if (c) {
    go(c.path)
    cmdOpen.value = false
  }
}

function go(path) {
  router.push(path)
}

function toggleFav() {
  const on = toggleFavorite(route.path, route.meta?.title || route.path)
  ElMessage.success(on ? '已收藏' : '已取消收藏')
}

// 全局快捷键
let gKey = false
let gTimer = null
const G_MAP = { s: '/start', t: '/my-tasks', f: '/findings', d: '/dispatch', w: '/waivers', r: '/report' }

function onKeydown(e) {
  const tag = (e.target?.tagName || '').toLowerCase()
  const typing = tag === 'input' || tag === 'textarea' || e.target?.isContentEditable

  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') {
    e.preventDefault()
    cmdOpen.value = true
    return
  }
  if (typing) return

  if (e.key === '?') {
    e.preventDefault()
    helpDlg.value = true
    return
  }
  if (e.key === 'g') {
    gKey = true
    clearTimeout(gTimer)
    gTimer = setTimeout(() => (gKey = false), 900)
    return
  }
  if (gKey && G_MAP[e.key]) {
    gKey = false
    clearTimeout(gTimer)
    go(G_MAP[e.key])
  }
}

onMounted(() => window.addEventListener('keydown', onKeydown))
onUnmounted(() => {
  window.removeEventListener('keydown', onKeydown)
  clearTimeout(gTimer)
})

bindActivity()
const stopIdle = startIdleWatch(() => {
  ElMessage.warning(`闲置已满 ${IDLE_MINUTES} 分钟，已自动登出`)
  router.replace('/login')
})
onUnmounted(() => stopIdle && stopIdle())
const current = computed(() => projects.find((p) => p.id === project.value))
const hasData = computed(() => project.value === 'ENG')

const p0Open = computed(
  () => findings.filter((f) => f.sev === 'P0' && !['已关闭', '已豁免'].includes(f.status)).length,
)
const stuck = computed(() => tasks.filter((t) => t.result === '卡住').length)

const nav = computed(() => [
  {
    title: '概览',
    items: [
      { path: '/start', label: '开始使用', icon: 'Flag' },
      { path: '/my-tasks', label: '我的待办', icon: 'AlarmClock' },
      { path: '/dashboard', label: '总览看板', icon: 'DataBoard' },
      { path: '/projects', label: '项目与候选', icon: 'Files' },
      { path: '/baseline', label: '形态基线', icon: 'Notebook' },
      { path: '/deploy', label: '部署与入口', icon: 'Monitor' },
    ],
  },
  {
    title: '体检（实然）',
    items: [
      { path: '/matrix', label: '能力矩阵', icon: 'Grid' },
      { path: '/tasks', label: '任务库与执行', icon: 'List', badge: stuck.value, badgeType: 'danger' },
      { path: '/dispatch', label: '派单与覆盖', icon: 'Promotion' },
      { path: '/findings', label: '缺口账本', icon: 'Warning', badge: p0Open.value, badgeType: 'danger' },
      { path: '/standards', label: '标准包与条款', icon: 'Collection' },
      { path: '/role-matrix', label: '角色能力矩阵', icon: 'UserFilled' },
      { path: '/role-tasks', label: '角色任务矩阵', icon: 'List' },
      { path: '/review-checklist', label: '评审清单', icon: 'List' },
      { path: '/binding', label: '项目绑定与裁剪', icon: 'SetUp' },
    ],
  },
  {
    title: '验收（决断）',
    items: [
      { path: '/gates', label: '门禁与计划', icon: 'CircleCheck', badge: 3, badgeType: 'warning' },
      { path: '/waivers', label: '豁免管理', icon: 'Tickets', badge: 1, badgeType: 'warning' },
      { path: '/signatures', label: '签字与快照', icon: 'Stamp' },
      { path: '/deliverables', label: '交付物', icon: 'Box' },
      { path: '/report', label: '一页纸报告', icon: 'Document' },
      { path: '/acceptance-letter', label: '验收单', icon: 'Tickets' },
      { path: '/rectify-notice', label: '整改通知单', icon: 'EditPen' },
    ],
  },
  {
    title: '协同',
    items: [
      { path: '/orders', label: '工单工作台', icon: 'Tickets' },
      { path: '/submissions', label: '三方提交', icon: 'Promotion' },
      { path: '/notifications', label: '消息中心', icon: 'Bell', badge: 0 },
      { path: '/glossary', label: '术语与编码', icon: 'Reading' },
      { path: '/audit', label: '审计日志', icon: 'Memo' },
      { path: '/settings', label: '设置与权限', icon: 'Setting' },
    ],
  },
])
</script>
