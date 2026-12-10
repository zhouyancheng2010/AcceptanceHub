<template>
  <div class="login-page">
    <div class="bg-layer"></div>
        <div class="bg-scrim"></div>
    <div class="bg-vignette"></div>

    <header class="page-brand">
      <span class="dot"></span>
      <b>AcceptanceHub</b>
      <span class="sep"></span>
      <span class="muted">验收与体检平台</span>
      <span class="ver">v0.1</span>
    </header>

    <main class="login-center">
      <div class="login-card wide">
        <div class="card-brand">
          <div class="logo-mark"><el-icon :size="18"><UserFilled /></el-icon></div>
          <div>
            <div class="card-title">注册账号</div>
            <div class="card-sub">账号由服务端创建；角色由邀请码决定</div>
          </div>
        </div>

        <el-form ref="formRef" :model="form" :rules="rules" label-position="top" @submit.prevent="submit()">
          <div class="grid2">
            <el-form-item label="用户名" prop="username">
              <el-input v-model="form.username" size="large" placeholder="2–64 位，不含控制字符" clearable />
            </el-form-item>
            <el-form-item label="显示名称" prop="name">
              <el-input v-model="form.name" size="large" placeholder="如：张三 / 开发AI" clearable />
            </el-form-item>
          </div>

          <el-form-item label="邀请码" prop="invite">
            <el-input v-model="form.invite" size="large" placeholder="向管理员索取；服务端校验" clearable>
              <template #prefix><el-icon><Key /></el-icon></template>
            </el-input>
            <div class="field-hint">邀请码决定角色（role_scope）；签字 / 甲方等受控角色必须由管理员发放对应邀请码</div>
          </el-form-item>

          <div class="grid2">
            <el-form-item label="密码" prop="password">
              <el-input v-model="form.password" size="large" :type="showP1 ? 'text' : 'password'" placeholder="至少 8 位">
                <template #suffix>
                  <span class="pwd-eye" role="button" tabindex="0" :aria-label="showP1 ? '隐藏密码' : '显示密码'" @click.stop="showP1 = !showP1">
                    <el-icon><component :is="showP1 ? 'View' : 'Hide'" /></el-icon>
                  </span>
                </template>
              </el-input>
            </el-form-item>
            <el-form-item label="确认密码" prop="password2">
              <el-input v-model="form.password2" size="large" :type="showP2 ? 'text' : 'password'" @keyup.enter="submit()">
                <template #suffix>
                  <span class="pwd-eye" role="button" tabindex="0" :aria-label="showP2 ? '隐藏密码' : '显示密码'" @click.stop="showP2 = !showP2">
                    <el-icon><component :is="showP2 ? 'View' : 'Hide'" /></el-icon>
                  </span>
                </template>
              </el-input>
            </el-form-item>
          </div>

          <el-alert
            v-if="error" :title="error" :description="errorFix" type="error"
            :closable="false" show-icon style="margin-bottom: 12px"
          />

          <el-button class="login-btn" type="primary" size="large" :loading="loading" @click="submit()">
            注 册
          </el-button>

          <div class="login-row" style="justify-content: center; gap: 6px">
            <span class="muted">已有账号？</span>
            <a @click="$router.push('/login')">去登录</a>
          </div>
        </el-form>

        <div class="demo-note">
          服务端以 PBKDF2-SHA256 存哈希，前端不保存口令；邀请码一次性、带有效期，由管理员签发。
        </div>
      </div>
    </main>

    <footer class="page-foot">
      账号仅由服务端创建 · 本页不保存任何口令
    </footer>
  </div>
</template>

<script setup>
import { reactive, ref } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { register } from '@/auth/session'

const router = useRouter()
const formRef = ref()
const loading = ref(false)
const error = ref('')
const errorFix = ref('')
const showP1 = ref(false)
const showP2 = ref(false)

const form = reactive({ username: '', name: '', invite: '', password: '', password2: '' })

const rules = {
  username: [
    { required: true, message: '请输入用户名', trigger: 'blur' },
    { min: 2, max: 64, message: '2–64 位字符', trigger: 'blur' },
  ],
  name: [{ required: true, message: '请输入显示名称', trigger: 'blur' }],
  // 邀请码是否有效由服务端判定（role_scope / 过期 / 已用），前端不重复实现校验
  password: [
    { required: true, message: '请输入密码', trigger: 'blur' },
    { min: 8, message: '至少 8 位', trigger: 'blur' },
  ],
  password2: [
    { required: true, message: '请再次输入密码', trigger: 'blur' },
    {
      validator: (_r, v, cb) => (v === form.password ? cb() : cb(new Error('两次输入不一致'))),
      trigger: 'blur',
    },
  ],
}

async function submit() {
  if (loading.value) return
  error.value = ''
  errorFix.value = ''
  formRef.value?.validate(async (ok) => {
    if (!ok) return
    loading.value = true
    const r = await register({
      username: form.username,
      name: form.name,
      password: form.password,
      invite: form.invite,
    })
    loading.value = false
    if (!r.ok) {
      // 服务端 error 与 fixes[0] 原样展示（如“缺少必填字段：invite”）
      error.value = r.error || '注册失败'
      errorFix.value = (Array.isArray(r.fixes) && r.fixes[0]) || r.hint || ''
      return
    }
    ElMessage.success(r.message || '注册成功，请使用新账号登录')
    router.replace({ path: '/login', query: { u: form.username } })
  })
}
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

.login-row { display: flex; align-items: center; justify-content: space-between; margin-top: 12px; font-size: 13px; }
.login-row a { color: #2563eb; cursor: pointer; }
.login-row a:hover { color: #1d4ed8; }
.login-row .muted { color: #6b7280; }

.field-hint { color: #9ca3af; font-size: 11.5px; line-height: 1.6; margin-top: 4px; }
.demo-box { margin-top: 22px; padding-top: 14px; border-top: 1px dashed #e6eaf2; }
.demo-title { color: #6b7280; font-size: 11.5px; margin-bottom: 8px; }
.demo-row { display: flex; align-items: center; gap: 10px; font-size: 12px; padding: 2px 0; color: #374151; }
.demo-row .mono { color: #1f2937; }
.demo-row .muted { color: #9ca3af; }
.demo-row .role { color: #6b7280; font-size: 11px; border: 1px solid #e6eaf2; border-radius: 999px; padding: 0 8px; }
.demo-note { margin-top: 16px; color: #9ca3af; font-size: 11.5px; line-height: 1.7; }

.pwd-eye {
  display: inline-flex; align-items: center; justify-content: center;
  width: 22px; height: 22px; cursor: pointer; border-radius: 4px;
  color: #9ca3af; font-size: 14px; user-select: none; transition: color .15s;
}
.pwd-eye:hover { color: #2563eb; }
.pwd-eye:focus-visible { outline: 2px solid #2563eb; outline-offset: 2px; border-radius: 4px; }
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
