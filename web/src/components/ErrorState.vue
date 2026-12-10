<template>
  <div class="state-box err">
    <el-icon :size="30" class="state-ico err"><WarningFilled /></el-icon>
    <div class="state-t">{{ meta.title }}</div>
    <div class="state-d">{{ meta.desc }}</div>
    <div v-if="detail" class="state-d mono" style="margin-top: 6px">{{ detail }}</div>

    <div class="state-a">
      <el-button size="small" type="primary" @click="$emit('retry')">{{ meta.action }}</el-button>
      <el-button size="small" text @click="$emit('help')">排查指引</el-button>
    </div>

    <div class="state-hint">
      提示：四种失败必须各有各的说法——未连接、超时、版本不符、无权限。
      「不知道」就显示「未知」，不能借用别的错误的文案。
    </div>
  </div>
</template>

<script setup>
import { computed } from 'vue'

const props = defineProps({
  kind: { type: String, default: 'offline' }, // offline | timeout | version | denied
  detail: { type: String, default: '' },
})
defineEmits(['retry', 'help'])

const MAP = {
  offline: { title: '无法连接服务', desc: '服务可能未启动、端口被占用，或防火墙拦截。', action: '重试连接' },
  timeout: { title: '服务响应超时', desc: '请求已发出但未在时限内返回，可能是数据量大或磁盘繁忙。', action: '重新请求' },
  version: { title: '前后端版本不一致', desc: '界面与服务端不是同一构建，证据与结论可能对不上。', action: '查看版本详情' },
  denied: { title: '无权访问', desc: '当前角色没有该操作权限（开发不可写裁决区）。', action: '申请权限' },
}

const meta = computed(() => MAP[props.kind] || MAP.offline)
</script>
