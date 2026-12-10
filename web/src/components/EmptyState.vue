<template>
  <div class="state-box">
    <el-icon :size="30" class="state-ico"><component :is="icon" /></el-icon>
    <div class="state-t">{{ title }}</div>
    <div v-if="desc" class="state-d">{{ desc }}</div>
    <div v-if="$slots.default" class="state-a"><slot /></div>
  </div>
</template>

<script setup>
defineProps({
  icon: { type: String, default: 'Document' },
  title: { type: String, required: true },
  desc: { type: String, default: '' },
})
</script>
