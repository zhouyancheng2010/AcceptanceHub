/**
 * 构建信息（DEP-B42 构建配对）。
 *
 * BUILD_ID 由 vite.config.js 在构建时注入（__BUILD_ID__），与后端
 * `GET /api/v1/health` 返回的 build_id 必须是同一个值——它们来自同一次发布。
 *
 * 判定规则：
 *   - 两端相同            → 正常
 *   - 任一端是 dev 前缀    → 仅告警（本地开发不阻断）
 *   - 两端不同且都不是 dev → 阻断进入（见 main.js），提示整套重新部署
 */
export const BUILD_ID = typeof __BUILD_ID__ !== 'undefined' ? __BUILD_ID__ : 'dev-local'

export function isDevBuild(id = BUILD_ID) {
  return !id || String(id).startsWith('dev')
}

/**
 * 比对前端与后端构建 ID。
 * @returns {{ok:boolean, blocked:boolean, reason:string, frontend:string, backend:string}}
 */
export function compareBuild(frontendId, backendId, { devMode = false } = {}) {
  const f = String(frontendId || '')
  const b = String(backendId || '')
  if (!b) {
    return { ok: false, blocked: false, reason: '后端健康检查未返回 build_id（旧版本后端）', frontend: f, backend: b }
  }
  if (f === b) {
    return { ok: true, blocked: false, reason: '前后端构建一致', frontend: f, backend: b }
  }
  // 开发模式（vite dev server）下前后端本就各自构建，只提示不阻断；
  // 阻断只用于生产构建——那里的 BUILD_ID 来自同一次发布。
  if (devMode || isDevBuild(f) || isDevBuild(b)) {
    return { ok: false, blocked: false, reason: '开发模式：前后端构建号不同，仅提示', frontend: f, backend: b }
  }
  return { ok: false, blocked: true, reason: '前后端不是同一次构建', frontend: f, backend: b }
}
