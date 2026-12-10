<template>
  <div>
    <div class="grid g3" style="margin-bottom: 12px">
      <div class="kpi">
        <div class="k">全部消息</div>
        <div class="v">{{ total }}<small>条</small></div>
        <div class="f">缺口分派 / 豁免到期 / 签字完成 / 导出完成</div>
      </div>
      <div class="kpi warn">
        <div class="k">未读</div>
        <div class="v">{{ unreadCount }}</div>
        <div class="f">{{ unreadCount ? '逐条确认后可定位处理' : '全部已读' }}</div>
      </div>
      <div class="kpi ok">
        <div class="k">今日</div>
        <div class="v">{{ todayCount }}</div>
        <div class="f">{{ today }} · 按消息时间统计</div>
      </div>
    </div>

    <div class="grid notify-grid">
      <div class="card">
        <div class="card-h">
          <b>消息列表</b>
          <span class="sub">告警要处理、待办要跟进、完成只是回执</span>
          <span class="right row" style="gap: 8px">
            <el-tag v-if="isClient" size="small" type="warning" effect="plain">甲方只读：不可标记已读</el-tag>
            <el-tooltip :disabled="!isClient" content="甲方只读，不能标记已读" placement="bottom">
              <span>
                <el-button
                  size="small" type="primary" plain
                  :disabled="isClient || unreadCount === 0"
                  @click="readAll"
                >
                  <el-icon><Select /></el-icon>全部标为已读
                </el-button>
              </span>
            </el-tooltip>
          </span>
        </div>

        <div class="row" style="flex-wrap: wrap; margin-bottom: 10px; gap: 8px">
          <el-radio-group v-model="type" size="small">
            <el-radio-button value="all">全部 {{ total }}</el-radio-button>
            <el-radio-button value="danger">告警 {{ countOf('danger') }}</el-radio-button>
            <el-radio-button value="warning">待办 {{ countOf('warning') }}</el-radio-button>
            <el-radio-button value="success">完成 {{ countOf('success') }}</el-radio-button>
            <el-radio-button value="info">信息 {{ countOf('info') }}</el-radio-button>
          </el-radio-group>
          <span class="spacer"></span>
          <span class="hint">只看未读</span>
          <el-switch v-model="onlyUnread" size="small" />
        </div>

        <div v-if="filtered.length" class="notice-list">
          <div v-for="n in filtered" :key="n.id" class="notice-row" :class="{ unread: !n.read }">
            <span class="nt-dot" :class="'d-' + n.type"></span>
            <div style="min-width: 0; flex: 1">
              <div class="row" style="gap: 6px; flex-wrap: wrap">
                <b style="font-size: 13px">{{ n.title }}</b>
                <el-tag size="small" :type="n.type" effect="plain">{{ typeName[n.type] || n.type }}</el-tag>
                <el-tag v-if="!n.read" size="small" type="danger" effect="dark" round>未读</el-tag>
                <el-tag v-else size="small" type="info" effect="plain">已读</el-tag>
              </div>
              <div class="hint" style="margin-top: 2px">{{ n.detail }}</div>
              <div class="hint mono" style="margin-top: 2px">{{ n.id }} · {{ n.at }}</div>
            </div>
            <div class="row" style="gap: 6px; flex: 0 0 auto">
              <el-tooltip :disabled="!isClient" content="甲方只读" placement="bottom">
                <span>
                  <el-button
                    size="small" text type="primary"
                    :disabled="n.read || isClient"
                    @click="markOne(n)"
                  >
                    {{ n.read ? '已读' : '标为已读' }}
                  </el-button>
                </span>
              </el-tooltip>
              <el-button size="small" type="primary" plain @click="locate(n)">
                <el-icon><Position /></el-icon>定位
              </el-button>
            </div>
          </div>
        </div>
        <EmptyState
          v-else
          title="暂无消息"
          desc="缺口分派、豁免到期、签字完成都会出现在这里"
        />
      </div>

      <div class="card">
        <div class="card-h"><b>通知通道</b><span class="sub">站内固定开启；邮件与 IM 为演示</span></div>

        <div class="chan-row">
          <div style="min-width: 0">
            <b>站内</b>
            <div class="hint">写入本页与右上角铃铛，登录后可见</div>
          </div>
          <el-tag size="small" type="success" effect="plain">已开启（固定）</el-tag>
        </div>

        <div class="chan-row">
          <div style="min-width: 0">
            <b>邮件</b>
            <div class="hint">发送到账号绑定邮箱；当前为演示开关</div>
          </div>
          <el-tooltip :disabled="!isClient" content="甲方只读，不能修改通道" placement="bottom">
            <span>
              <el-switch v-model="mail" :disabled="isClient" @change="onMailChange" />
            </span>
          </el-tooltip>
        </div>

        <div class="chan-block">
          <b>IM / Webhook</b>
          <div class="hint">企业微信 / 钉钉 / 飞书群机器人地址</div>
          <div class="row" style="margin-top: 6px">
            <el-input
              v-model="hook" size="small" clearable
              :disabled="isClient"
              placeholder="https://example.com/hooks/..."
            />
            <el-tooltip :disabled="!isClient" content="甲方只读，不能保存通道" placement="bottom">
              <span><el-button size="small" :disabled="isClient" @click="saveHook">保存</el-button></span>
            </el-tooltip>
          </div>
          <div v-if="savedHook" class="hint" style="margin-top: 4px">
            已保存（演示）：<span class="mono">{{ savedHook }}</span>
          </div>
        </div>

        <el-alert
          type="info" :closable="false" show-icon style="margin-top: 10px"
          title="真实实现需服务端投递与失败重试，本页为前端演示。"
        />
        <div v-if="isClient" class="hint" style="margin-top: 8px">
          甲方只读：通道配置由乙方管理员维护，本页不提供修改入口。
        </div>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import EmptyState from '@/components/EmptyState.vue'
import { app, isClient, logAudit, markAllRead, notify, unread } from '@/stores/app'

const router = useRouter()

const type = ref('all')
const onlyUnread = ref(false)
const mail = ref(false)
const hook = ref('')
const savedHook = ref('')

const typeName = { danger: '告警', warning: '待办', success: '完成', info: '信息' }

const total = computed(() => app.notifications.length)
const unreadCount = unread
const today = (() => {
  const d = new Date()
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`
})()
const todayCount = computed(() => app.notifications.filter((n) => n.at.startsWith(today)).length)

const filtered = computed(() =>
  app.notifications.filter(
    (n) => (type.value === 'all' || n.type === type.value) && (!onlyUnread.value || !n.read),
  ),
)

function countOf(t) {
  return app.notifications.filter((n) => n.type === t).length
}

function readAll() {
  if (isClient.value) return ElMessage.warning('甲方只读，不能标记已读')
  const n = unreadCount.value
  markAllRead()
  logAudit('notification.read_all', '消息中心', `标记 ${n} 条消息为已读`)
  ElMessage.success(`已将 ${n} 条消息标为已读`)
}

function markOne(n) {
  if (isClient.value) return ElMessage.warning('甲方只读，不能标记已读')
  if (n.read) return
  n.read = true
  logAudit('notification.read', n.id, n.title)
  ElMessage.success('已标记已读')
}

function locate(n) {
  if (!n.read && !isClient.value) {
    n.read = true
    logAudit('notification.read', n.id, n.title)
  }
  if (!n.to) {
    ElMessage.info('该消息没有关联页面')
    return
  }
  router.push(n.to)
}

function onMailChange(val) {
  if (isClient.value) return
  notify(val ? '邮件通知已启用（演示）' : '邮件通知已关闭（演示）', 'info', '通道设置仅保存在当前页面，刷新即失效')
}

function saveHook() {
  if (isClient.value) return ElMessage.warning('甲方只读，不能保存通道')
  const url = hook.value.trim()
  if (!url) return ElMessage.warning('请先填写 Webhook 地址')
  if (!/^https?:\/\//i.test(url)) return ElMessage.warning('Webhook 需以 http:// 或 https:// 开头')
  savedHook.value = url
  logAudit('notification.channel.save', 'IM/Webhook', url)
  notify('IM/Webhook 已保存（演示）', 'success', url)
  ElMessage.success('已保存（演示）')
}
</script>

<style scoped>
.notify-grid {
  grid-template-columns: minmax(0, 1.65fr) minmax(0, 1fr);
  align-items: start;
}
.notice-list {
  border-top: 1px solid var(--ah-border);
}
.notice-row {
  display: flex;
  align-items: flex-start;
  gap: 10px;
  padding: 11px 2px;
  border-bottom: 1px solid #f1f4f9;
}
.notice-row:hover {
  background: #fafbfe;
}
.notice-row.unread b {
  color: #111827;
}
.notice-row:not(.unread) b {
  color: #6b7280;
  font-weight: 600;
}
.nt-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  margin-top: 6px;
  flex: 0 0 8px;
  background: #9ca3af;
}
.nt-dot.d-danger { background: var(--ah-danger); }
.nt-dot.d-warning { background: var(--ah-warn); }
.nt-dot.d-success { background: var(--ah-ok); }
.nt-dot.d-info { background: var(--ah-primary); }
.chan-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  padding: 10px 0;
  border-bottom: 1px solid #f1f4f9;
}
.chan-block {
  padding: 10px 0 0;
}
@media (max-width: 1280px) {
  .notify-grid { grid-template-columns: minmax(0, 1fr); }
}
</style>
