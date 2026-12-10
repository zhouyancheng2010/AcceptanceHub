<template>
  <div class="ah-skel" :class="`ah-skel--${type}`" role="status" aria-busy="true" aria-live="polite">
    <span class="ah-skel__sr">加载中，请稍候…</span>

    <!-- 页面级：标题 + 副标题 + 内容行 -->
    <template v-if="type === 'page'">
      <div class="ah-skel__head">
        <div class="ah-skel__bar ah-skel__bar--title"></div>
        <div class="ah-skel__bar ah-skel__bar--sub"></div>
      </div>
      <div class="ah-skel__rows">
        <div v-for="r in count" :key="r" class="ah-skel__row">
          <div class="ah-skel__bar ah-skel__bar--line"></div>
          <div class="ah-skel__bar ah-skel__bar--line ah-skel__bar--short"></div>
        </div>
      </div>
    </template>

    <!-- 表格级：表头 + N 行 × 5 列 -->
    <div v-else-if="type === 'table'" class="ah-skel__table" aria-hidden="true">
      <div class="ah-skel__tr ah-skel__tr--head">
        <div v-for="c in 5" :key="c" class="ah-skel__cell ah-skel__cell--head"></div>
      </div>
      <div v-for="r in count" :key="r" class="ah-skel__tr">
        <div v-for="c in 5" :key="c" class="ah-skel__cell"></div>
      </div>
    </div>

    <!-- 卡片级：N 张卡片 -->
    <div v-else-if="type === 'card'" class="ah-skel__cards">
      <div v-for="r in count" :key="r" class="ah-skel__card">
        <div class="ah-skel__bar ah-skel__bar--title"></div>
        <div class="ah-skel__bar ah-skel__bar--line"></div>
        <div class="ah-skel__bar ah-skel__bar--line ah-skel__bar--short"></div>
      </div>
    </div>

    <!-- 表单级：N 行「标签 + 输入框」 -->
    <div v-else-if="type === 'form'" class="ah-skel__form">
      <div v-for="r in count" :key="r" class="ah-skel__field">
        <div class="ah-skel__bar ah-skel__bar--label"></div>
        <div class="ah-skel__bar ah-skel__bar--input"></div>
      </div>
    </div>

    <!-- 列表级（默认兜底）：N 行 -->
    <div v-else class="ah-skel__rows">
      <div v-for="r in count" :key="r" class="ah-skel__row">
        <div class="ah-skel__bar ah-skel__bar--line"></div>
        <div class="ah-skel__bar ah-skel__bar--line ah-skel__bar--short"></div>
      </div>
    </div>
  </div>
</template>

<script setup>
/**
 * PerfSkeleton —— 首屏 / 页面切换的加载占位（请求 >300ms 时使用）。
 *
 * props:
 *   rows: Number 占位行数，1–20，默认 4
 *   type: 'page' | 'table' | 'list' | 'card' | 'form'，默认 'page'
 *
 * 用法（views 里）：
 *   <PerfSkeleton v-if="loading" :rows="6" type="table" />
 * 已全局注册，无需 import；也可 `import PerfSkeleton from '@/components/PerfSkeleton.vue'`。
 *
 * 纯 CSS 动画（shimmer），`prefers-reduced-motion: reduce` 时关闭动画只保留静态灰块。
 */
import { computed } from 'vue'

const props = defineProps({
  rows: { type: Number, default: 4 },
  type: {
    type: String,
    default: 'page',
    validator: (v) => ['page', 'table', 'list', 'card', 'form'].includes(v),
  },
})

const count = computed(() => {
  const n = Math.floor(Number(props.rows) || 0)
  return Math.min(20, Math.max(1, n || 4))
})
</script>

<style scoped>
.ah-skel {
  --ah-skel-base: #e9edf5;
  --ah-skel-hi: #f6f8fc;
  display: block;
  width: 100%;
  box-sizing: border-box;
}

.ah-skel__sr {
  position: absolute;
  width: 1px;
  height: 1px;
  margin: -1px;
  padding: 0;
  overflow: hidden;
  clip: rect(0 0 0 0);
  white-space: nowrap;
  border: 0;
}

.ah-skel__bar,
.ah-skel__cell {
  border-radius: 6px;
  background: linear-gradient(
    90deg,
    var(--ah-skel-base) 25%,
    var(--ah-skel-hi) 37%,
    var(--ah-skel-base) 63%
  );
  background-size: 400% 100%;
  animation: ah-skel-shimmer 1.3s ease-in-out infinite;
}

.ah-skel__head {
  margin-bottom: 18px;
}
.ah-skel__bar--title {
  height: 22px;
  width: 42%;
  margin-bottom: 10px;
}
.ah-skel__bar--sub {
  height: 12px;
  width: 26%;
}

.ah-skel__rows {
  display: flex;
  flex-direction: column;
  gap: 12px;
}
.ah-skel__row {
  display: flex;
  gap: 14px;
}
.ah-skel__bar--line {
  height: 14px;
  flex: 1 1 auto;
}
.ah-skel__bar--short {
  flex: 0 0 22%;
}

.ah-skel__table {
  border: 1px solid var(--ah-border, #e6eaf2);
  border-radius: var(--ah-radius, 10px);
  overflow: hidden;
  background: var(--ah-card, #fff);
}
.ah-skel__tr {
  display: grid;
  grid-template-columns: repeat(5, 1fr);
  gap: 12px;
  padding: 12px 14px;
  border-top: 1px solid var(--ah-border, #e6eaf2);
}
.ah-skel__tr--head {
  border-top: 0;
  background: #f8fafd;
}
.ah-skel__cell {
  height: 12px;
}
.ah-skel__cell--head {
  height: 10px;
  opacity: 0.85;
}

.ah-skel__cards {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(220px, 1fr));
  gap: 14px;
}
.ah-skel__card {
  padding: 14px;
  border: 1px solid var(--ah-border, #e6eaf2);
  border-radius: var(--ah-radius, 10px);
  background: var(--ah-card, #fff);
}
.ah-skel__card .ah-skel__bar + .ah-skel__bar {
  margin-top: 10px;
}

.ah-skel__form {
  display: flex;
  flex-direction: column;
  gap: 16px;
  max-width: 560px;
}
.ah-skel__field {
  display: flex;
  flex-direction: column;
  gap: 8px;
}
.ah-skel__bar--label {
  height: 11px;
  width: 18%;
}
.ah-skel__bar--input {
  height: 34px;
  width: 100%;
}

@keyframes ah-skel-shimmer {
  0% {
    background-position: 100% 50%;
  }
  100% {
    background-position: 0 50%;
  }
}

/* 无障碍 / 低端机：尊重「减少动态效果」设置，不做位移动画 */
@media (prefers-reduced-motion: reduce) {
  .ah-skel__bar,
  .ah-skel__cell {
    animation: none;
    background: var(--ah-skel-base);
  }
}
</style>
