<template>
  <div class="login-page">
    <!-- 整屏背景层 -->
    <div class="bg-layer"></div>
        <div class="bg-scrim"></div>
    <div class="bg-vignette"></div>

    <!-- 顶部品牌（悬浮） -->
    <header class="page-brand">
      <span class="dot"></span>
      <b>AcceptanceHub</b>
      <span class="sep"></span>
      <span class="muted">验收与体检平台</span>
      <span class="ver">v0.1</span>
    </header>

    <!-- 中央悬浮登录卡 -->
    <main class="login-center">
      <div class="login-card">
        <div class="card-brand">
          <div class="logo-mark"><el-icon :size="18"><Lock /></el-icon></div>
          <div>
            <div class="card-title">登录控制台</div>
            <div class="card-sub">证据可复核 · 漏项可检出 · 签字可追溯</div>
          </div>
        </div>

        <el-form :model="form" label-position="top" @submit.prevent="submit()" class="login-form">
          <el-form-item label="账号">
            <el-input v-model="form.username" size="large" placeholder="用户名" clearable @keyup.enter="submit()">
              <template #prefix><el-icon><User /></el-icon></template>
            </el-input>
          </el-form-item>
          <el-form-item label="密码">
            <el-input
              v-model="form.password" size="large"
              :type="showPwd ? 'text' : 'password'"
              placeholder="密码" @keyup.enter="submit()"
            >
              <template #prefix><el-icon><Key /></el-icon></template>
              <template #suffix>
                <span
                  class="pwd-eye" role="button" tabindex="0"
                  :aria-label="showPwd ? '隐藏密码' : '显示密码'"
                  :title="showPwd ? '隐藏密码' : '显示密码'"
                  @click.stop="showPwd = !showPwd"
                  @keydown.enter.stop="showPwd = !showPwd"
                >
                  <el-icon><component :is="showPwd ? 'View' : 'Hide'" /></el-icon>
                </span>
              </template>
            </el-input>
          </el-form-item>

          <el-alert
            v-if="error" :title="error" :description="errorHint" type="error"
            :closable="false" show-icon style="margin-bottom: 12px"
          />

          <el-button class="login-btn" type="primary" size="large" :loading="loading" @click="submit()">
            登 录
          </el-button>

          <div class="login-row">
            <el-checkbox v-model="form.remember">记住我</el-checkbox>
            <span class="row" style="gap: 14px">
              <a @click="forgot">忘记密码？</a>
              <a @click="$router.push('/register')">注册账号</a>
            </span>
          </div>
        </el-form>

        <div class="mode-chip" :class="session.mode">
          <el-icon :size="12"><component :is="session.mode === 'backend' ? 'Connection' : 'Monitor'" /></el-icon>
          <span v-if="session.mode === 'backend'">已连接后端：账号由服务端校验</span>
          <span v-else>未连接后端：离线演示（不能登录）</span>
        </div>

        <template v-if="accounts.length">
          <div class="demo-toggle" @click="showDemo = !showDemo">
            <span>演示账号</span>
            <span class="spacer"></span>
            <el-icon :size="12"><component :is="showDemo ? 'ArrowUp' : 'ArrowDown'" /></el-icon>
          </div>

          <div v-if="showDemo" class="demo-box">
            <div class="demo-note" style="margin-top: 0; margin-bottom: 6px">
              仅 DEV 使用：口令来自 VITE_DEMO_PASS，不在前端源码里；点击后仍走服务端 /auth/login
            </div>
            <div v-for="a in accounts" :key="a.username" class="demo-row">
              <span class="mono">{{ a.username }}</span>
              <span class="spacer"></span>
              <span class="role">{{ a.roleName }}</span>
              <a class="demo-login" @click="demoLogin(a)">一键登录</a>
            </div>
          </div>
        </template>
      </div>
    </main>

    <footer class="page-foot">
      会话闲置 {{ idle }} 分钟自动登出 · 令牌仅存本标签页 · 内部确认签字（非法律签名）
    </footer>
  </div>
</template>

<script setup>
import { onMounted, reactive, ref } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { IDLE_MINUTES, applyUser, demoAccounts, demoPassword, login, session } from '@/auth/session'

const route = useRoute()
const router = useRouter()
const loading = ref(false)
const error = ref('')
const errorHint = ref('')
const showDemo = ref(false)
const showPwd = ref(false)
const accounts = demoAccounts()
const idle = IDLE_MINUTES

const form = reactive({ username: '', password: '', remember: true })

// 按 kind 分级（network/timeout/auth/invalid/server…），绝不把失败一律说成“后端未启动”
const KIND_TEXT = {
  network: '无法连接服务器',
  timeout: '服务器响应超时',
  auth: '登录失败',
  invalid: '请求被服务端拒绝',
  forbidden: '当前账号无权限',
  server: '服务端异常',
  conflict: '状态冲突',
  notfound: '接口不存在',
  ratelimit: '请求过于频繁',
  unknown: '登录失败',
}

function kindOf(r) {
  const k = r.kind || 'unknown'
  const code = String(r.code || '')
  // 服务端登录失败按 200 + ok:false 返回（client.classify 归为 unknown）：按业务码还原分级
  if (k === 'unknown' && /^ACC-401/.test(code)) return 'auth'
  if (k === 'unknown' && /^ACC-403/.test(code)) return 'forbidden'
  return k
}

function describe(r) {
  const kind = kindOf(r)
  const server = String(r.error || '').trim()
  const fix = (Array.isArray(r.fixes) && r.fixes[0]) || ''
  const label = KIND_TEXT[kind] || KIND_TEXT.unknown
  errorHint.value = fix || r.hint || ''

  if (kind === 'network') {
    return server && !/无法连接|Failed to fetch/i.test(server) ? `${label}：${server}` : `${label}（网络或端口不通）`
  }
  if (kind === 'timeout') return `${label}（可稍后重试或检查网络）`
  if (kind === 'server') return server && server !== label ? `${label}：${server}` : label
  // auth / invalid / forbidden / conflict：服务端文案最精确（如“密码错误”“账号不存在”“缺少必填字段”）
  if (server) return server
  return label
}

function go() {
  const to = String(route.query.redirect || '/start')
  router.replace(to.startsWith('/') ? to : '/dashboard')
}

async function submit() {
  if (loading.value) return
  error.value = ''
  errorHint.value = ''
  loading.value = true
  const r = await login(form.username, form.password)
  loading.value = false
  if (!r.ok) {
    error.value = describe(r)
    return
  }
  // 登录成功：写入会话（uid/name/role/projects），令牌已由 api/auth 存 sessionStorage
  const user = applyUser(r.data, form.username)
  form.password = ''
  ElMessage.success(`欢迎回来，${user.name || form.username}`)
  go()
}

function demoLogin(account) {
  form.username = account.username
  form.password = demoPassword()
  submit()
}

function forgot() {
  ElMessage.info('请联系管理员在服务端重置口令（前端不提供自助重置，也不保存任何口令）')
}

onMounted(() => {
  const pre = String(route.query.u || '')
  if (pre) form.username = pre
  const demo = String(route.query.demo || '')
  if (demo) {
    const acc = accounts.find((a) => a.username === demo)
    if (acc) demoLogin(acc)
  }
})
</script>

<style scoped>
/* 整屏科技感背景（保持）+ 白色登录卡（按需） */
.login-page {
  position: relative; min-height: 100vh; display: flex; flex-direction: column;
  overflow: hidden; background: #071022;
}
.bg-layer {
  position: absolute; inset: -6%;
  background-image: url('@/assets/login-bg.jpg');
  background-size: cover; background-position: center;
  filter: blur(2.5px) saturate(1.0) brightness(0.9);
  animation: slowzoom 60s ease-in-out infinite alternate;
}
.bg-scrim {
  position: absolute; inset: 0;
  background:
      linear-gradient(180deg, rgba(7, 18, 40, .72) 0%, rgba(9, 24, 52, .48) 38%, rgba(6, 14, 32, .80) 100%),
      radial-gradient(110% 80% at 50% 45%, rgba(12, 32, 68, .30) 0%, rgba(5, 12, 28, .66) 100%);
}
.bg-vignette {
  position: absolute; inset: 0;
  background: radial-gradient(115% 85% at 50% 45%, transparent 42%, rgba(3, 8, 18, .62) 100%);
}
@keyframes slowzoom {
  0% { transform: scale(1.0); }
  100% { transform: scale(1.06); }
}
@media (prefers-reduced-motion: reduce) { .bg-layer { animation: none; } }

/* 顶部悬浮品牌 */
.page-brand {
  position: relative; z-index: 2; display: flex; align-items: center; gap: 9px;
  padding: 22px 30px; color: #eaf1ff;
}
.page-brand .dot { width: 12px; height: 12px; border-radius: 4px; background: #60a5fa; box-shadow: 0 0 16px #3b82f6; }
.page-brand b { font-size: 15px; letter-spacing: .3px; }
.page-brand .sep { width: 1px; height: 14px; background: rgba(160, 190, 235, .3); }
.page-brand .muted { color: #9db8e8; font-size: 12px; }
.page-brand .ver { color: #6f89b3; font-size: 11px; }

/* 中央白卡 */
.login-center::before {
  content: '';
  position: absolute; width: 640px; height: 640px; border-radius: 50%;
  background: radial-gradient(circle, rgba(47, 107, 255, .26), transparent 66%);
  filter: blur(10px);
  z-index: 0;
}
.login-center > * { position: relative; z-index: 1; }
.login-center {
  position: relative; z-index: 2; flex: 1;
  display: flex; align-items: center; justify-content: center;
  padding: 18px 24px 36px;
}
.login-card::before {
  content: '';
  position: absolute; left: 14px; right: 14px; top: 0; height: 1px;
  background: linear-gradient(90deg, transparent, rgba(255,255,255,.9), transparent);
}
.login-card {
  width: 404px; max-width: 100%;
  padding: 32px 30px 24px;
  position: relative;
  border-radius: 14px;
  background: #ffffff;
  border: 1px solid rgba(226, 235, 250, .9);
  box-shadow: 0 34px 90px rgba(2, 6, 16, .62), 0 10px 30px rgba(2, 6, 16, .38), 0 0 0 1px rgba(255, 255, 255, .85);
}
.login-card.wide { width: 452px; max-height: 88vh; overflow: auto; }

.card-brand { display: flex; align-items: center; gap: 12px; margin-bottom: 24px; }
.logo-mark {
  width: 38px; height: 38px; border-radius: 11px; flex: 0 0 38px;
  display: flex; align-items: center; justify-content: center;
  background: linear-gradient(140deg, #2563eb, #0ea5e9);
  box-shadow: 0 6px 18px rgba(37, 99, 235, .35);
  color: #fff;
}
.card-title { color: #0f172a; font-size: 17px; font-weight: 600; letter-spacing: .2px; }
.card-sub { color: #8a93a6; font-size: 11.5px; margin-top: 4px; letter-spacing: .2px; }

/* 白卡里的表单保持浅色 */
.login-card :deep(.el-form-item__label) { color: #374151; font-size: 12.5px; }
.login-card :deep(.el-input__wrapper) { box-shadow: inset 0 0 0 1px #dbe3ef; background: #fbfcfe; }
.login-card :deep(.el-input__wrapper.is-focus) { box-shadow: inset 0 0 0 1px #2563eb, 0 0 0 3px rgba(37, 99, 235, .12); }
.login-card :deep(.el-input__inner) { color: #111827; }
.login-card :deep(.el-checkbox__label) { color: #4b5563; }
.login-card :deep(.el-select__wrapper) { box-shadow: inset 0 0 0 1px #dbe3ef; background: #fbfcfe; }

.login-btn {
  width: 100%;
  background: linear-gradient(135deg, #2563eb, #1d4ed8);
  border: none;
  box-shadow: 0 10px 24px rgba(37, 99, 235, .30);
}
.login-btn:hover { background: linear-gradient(135deg, #3b82f6, #2563eb); }

.pwd-eye {
  display: inline-flex; align-items: center; justify-content: center;
  width: 22px; height: 22px; cursor: pointer; border-radius: 4px;
  color: #9ca3af; font-size: 14px; user-select: none; transition: color .15s;
}
.pwd-eye:hover { color: #2563eb; }
.pwd-eye:focus-visible { outline: 2px solid #2563eb; outline-offset: 2px; border-radius: 4px; }
.login-row { display: flex; align-items: center; justify-content: space-between; margin-top: 12px; font-size: 13px; }
.login-row a { color: #2563eb; cursor: pointer; }
.login-row a:hover { color: #1d4ed8; }
.login-row .muted { color: #6b7280; }

.mode-chip {
  margin-top: 16px; display: inline-flex; align-items: center; gap: 6px;
  padding: 4px 10px; border-radius: 999px; font-size: 11.5px;
  background: #f7f9fc; border: 1px solid #e6eaf2; color: #6b7280;
}
.mode-chip.backend { background: #f0fdf4; border-color: #bbf7d0; color: #15803d; }
.demo-toggle {
  margin-top: 22px; padding-top: 14px; border-top: 1px solid #eef1f6;
  display: flex; align-items: center; gap: 6px;
  font-size: 11.5px; color: #9ca3af; cursor: pointer; user-select: none;
}
.demo-toggle:hover { color: #6b7280; }
.demo-box { margin-top: 10px; }
.demo-title { color: #6b7280; font-size: 11.5px; margin-bottom: 8px; }
.demo-row { display: flex; align-items: center; gap: 10px; font-size: 12px; padding: 2px 0; color: #374151; }
.demo-row .mono { color: #1f2937; }
.demo-row .muted { color: #9ca3af; }
.demo-row .role { color: #6b7280; font-size: 11px; border: 1px solid #e6eaf2; border-radius: 999px; padding: 0 8px; }
.demo-row .demo-login { color: #2563eb; font-size: 11.5px; cursor: pointer; }
.demo-row .demo-login:hover { color: #1d4ed8; }
.demo-note { margin-top: 16px; color: #9ca3af; font-size: 11.5px; line-height: 1.7; }

.grid2 { display: grid; grid-template-columns: 1fr 1fr; gap: 0 12px; }
@media (max-width: 520px) { .grid2 { grid-template-columns: 1fr; } }

.page-foot {
  position: relative; z-index: 2; text-align: center; padding: 0 24px 22px;
  color: #5f779c; font-size: 11.5px; letter-spacing: .2px;
}
@media (max-width: 520px) {
  .page-brand { padding: 16px 18px; }
  .login-card { padding: 20px 18px 16px; }
}
</style>
