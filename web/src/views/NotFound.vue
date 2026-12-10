<template>
  <div class="card" style="max-width: 720px; margin: 40px auto; text-align: center">
    <el-result icon="warning" title="页面不存在" sub-title="链接可能已失效，或该页面已并入其他模块">
      <template #extra>
        <div class="hint" style="margin-bottom: 12px">
          当前地址：<span class="mono">{{ $route.fullPath }}</span>
        </div>
        <el-button size="small" @click="$router.back()">返回上一页</el-button>
        <el-button size="small" type="primary" @click="$router.push('/dashboard')">回到总览</el-button>
      </template>
    </el-result>
    <div class="hint" style="margin-top: 8px">
      常见原因：页面已合并（绑定/签字/设置已并入其他页）、或链接仍指向旧路由。
    </div>
  </div>
</template>

<script setup></script>
