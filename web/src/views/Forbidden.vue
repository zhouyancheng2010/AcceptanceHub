<template>
  <div class="card" style="max-width: 720px; margin: 40px auto; text-align: center">
    <el-result icon="error" title="403 无权访问" :sub-title="sub">
      <template #extra>
        <div class="hint" style="margin-bottom: 14px">
          当前角色：<b>{{ roleText }}</b>　·　需要角色：<b>管理员 / 验收方</b>
        </div>
        <el-button size="small" @click="$router.back()">返回上一页</el-button>
        <el-button size="small" type="primary" @click="$router.push('/dashboard')">回到总览</el-button>
      </template>
    </el-result>
    <div class="hint">
      甲方（只读）可以查看体检结果、验收报告与各类文书，但不能修改配置、不能签字。
      如需变更，请通过「整改通知单」发起。
    </div>
  </div>
</template>

<script setup>
import { computed } from 'vue'
import { useRoute } from 'vue-router'
import { session } from '@/auth/session'

const route = useRoute()
const roleText = computed(() => session.user?.roleName || '未登录')
const sub = computed(() =>
  route.query.from ? `你没有权限访问：${route.query.from}` : '该页面仅对管理员与验收方开放',
)
</script>
