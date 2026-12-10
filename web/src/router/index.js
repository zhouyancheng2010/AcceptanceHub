import { createRouter, createWebHashHistory } from 'vue-router'

const routes = [
  { path: '/login', name: 'login', component: () => import('@/views/Login.vue'), meta: { title: '登录', public: true } },
  { path: '/register', name: 'register', component: () => import('@/views/Register.vue'), meta: { title: '注册', public: true } },
  { path: '/', redirect: '/start' },
  { path: '/start', name: 'start', component: () => import('@/views/Start.vue'), meta: { title: '开始使用' } },
  { path: '/my-tasks', name: 'myTasks', component: () => import('@/views/MyTasks.vue'), meta: { title: '我的待办' } },
  { path: '/dashboard', name: 'dashboard', component: () => import('@/views/Dashboard.vue'), meta: { title: '总览看板' } },
  { path: '/projects', name: 'projects', component: () => import('@/views/Projects.vue'), meta: { title: '项目与候选版本' } },
  { path: '/baseline', name: 'baseline', component: () => import('@/views/Baseline.vue'), meta: { title: '形态基线' } },
  { path: '/deploy', name: 'deploy', component: () => import('@/views/DeployInfo.vue'), meta: { title: '部署与入口' } },
  { path: '/matrix', name: 'matrix', component: () => import('@/views/Matrix.vue'), meta: { title: '能力矩阵' } },
  { path: '/tasks', name: 'tasks', component: () => import('@/views/Tasks.vue'), meta: { title: '任务库与执行' } },
  { path: '/dispatch', name: 'dispatch', component: () => import('@/views/Dispatch.vue'), meta: { title: '派单与覆盖清单' } },
  { path: '/findings', name: 'findings', component: () => import('@/views/Findings.vue'), meta: { title: '缺口账本' } },
  { path: '/role-matrix', name: 'roleMatrix', component: () => import('@/views/RoleMatrix.vue'), meta: { title: '角色能力矩阵' } },
    { path: '/review-checklist', name: 'reviewChecklist', component: () => import('@/views/ReviewChecklist.vue'), meta: { title: '评审清单（八维度）' } },
  { path: '/role-tasks', name: 'roleTasks', component: () => import('@/views/RoleTasks.vue'), meta: { title: '角色任务矩阵' } },
  { path: '/intake', name: 'intake', component: () => import('@/views/TestIntake.vue'), meta: { title: '测试资料与证据' } },
  { path: '/standards', name: 'standards', component: () => import('@/views/Standards.vue'), meta: { title: '标准包与条款' } },
  { path: '/binding', name: 'binding', component: () => import('@/views/Binding.vue'), meta: { title: '项目绑定与裁剪', roles: ['admin', 'qs'] }  },
  { path: '/gates', name: 'gates', component: () => import('@/views/Gates.vue'), meta: { title: '门禁与验收计划', roles: ['admin', 'qs'] }  },
  { path: '/waivers', name: 'waivers', component: () => import('@/views/Waivers.vue'), meta: { title: '豁免管理', roles: ['admin', 'qs'] }  },
  { path: '/signatures', name: 'signatures', component: () => import('@/views/Signatures.vue'), meta: { title: '签字与快照', roles: ['admin', 'qs'] }  },
  { path: '/deliverables', name: 'deliverables', component: () => import('@/views/Deliverables.vue'), meta: { title: '交付物' } },
  { path: '/orders', name: 'orders', component: () => import('@/views/Orders.vue'), meta: { title: '工单工作台' } },
  { path: '/submissions', name: 'submissions', component: () => import('@/views/Submissions.vue'), meta: { title: '三方提交', roles: ['admin', 'qs'] }  },
  { path: '/audit', name: 'audit', component: () => import('@/views/Audit.vue'), meta: { title: '审计日志', roles: ['admin', 'qs', 'dev', 'wb', 'bb'] }  },
  { path: '/report', name: 'report', component: () => import('@/views/Report.vue'), meta: { title: '一页纸报告' } },
  { path: '/acceptance-letter', name: 'letter', component: () => import('@/views/AcceptanceLetter.vue'), meta: { title: '验收单' } },
  { path: '/rectify-notice', name: 'rectify', component: () => import('@/views/RectifyNotice.vue'), meta: { title: '整改通知单' } },
  { path: '/notifications', name: 'notifications', component: () => import('@/views/Notifications.vue'), meta: { title: '消息中心' } },
  { path: '/glossary', name: 'glossary', component: () => import('@/views/Glossary.vue'), meta: { title: '术语与编码' } },
  { path: '/settings', name: 'settings', component: () => import('@/views/Settings.vue'), meta: { title: '设置与权限', roles: ['admin', 'qs'] }  },
  { path: '/403', name: 'forbidden', component: () => import('@/views/Forbidden.vue'), meta: { title: '无权访问', roles: [] } },
  { path: '/:pathMatch(.*)*', name: 'notfound', component: () => import('@/views/NotFound.vue'), meta: { title: '页面不存在' } },
]

import { restore, session } from '@/auth/session'

const router = createRouter({
  history: createWebHashHistory(),
  routes,
  scrollBehavior: () => ({ top: 0 }),
})

// 未登录一律拦截，登录后回跳原地址
router.beforeEach((to) => {
  if (to.meta.public) return true
  restore()
  if (!session.user) {
    return { path: '/login', query: { redirect: to.fullPath } }
  }
  // 角色级控制：甲方（只读）不能进配置/签字/门禁/审计类页面
  const need = to.meta.roles
  if (Array.isArray(need) && need.length && !need.includes(session.user.role)) {
    return { path: '/403', query: { from: to.fullPath } }
  }
  return true
})

export default router
