// auth.cpp — Bearer 令牌校验（token 只存 sha256，可撤销、可过期）
#include "auth.h"

#include <algorithm>
#include <stdexcept>

#include "db.h"
#include "tenant.h"
#include "util.h"

namespace {

AuthContext fail(int status, const std::string& error, const std::string& code) {
  (void)status;
  AuthContext ctx;
  ctx.ok = false;
  ctx.error = error;
  ctx.code = code;
  return ctx;
}

}  // namespace

namespace auth {

std::string token_hash(const std::string& token) { return ah::sha256_hex(token); }

AuthContext authenticate(const httplib::Request& req) {
  std::string header = req.get_header_value("Authorization");
  std::string trimmed = ah::trim(header);
  const std::string prefix = "bearer ";
  if (ah::to_lower(trimmed).compare(0, prefix.size(), prefix) != 0) {
    return fail(401, "缺少 Authorization: Bearer 令牌", "ACC-401-001");
  }
  std::string token = ah::trim(trimmed.substr(prefix.size()));
  if (token.empty()) {
    return fail(401, "Bearer 令牌为空", "ACC-401-001");
  }

  sqlite3* db = db_handle();
  if (!db) return fail(500, "数据库未初始化", "ACC-500-001");

  // 009 是 SQL 脚本，无法在纯 SQL 里做条件 DDL；这里幂等补齐 api_token.tenant_id
  // （PRAGMA table_info 判断，缺列才 ALTER，重复启动安全）。
  ahtenant::ensure_schema();

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ahdb::Stmt stmt(
        "SELECT t.id, t.user_id, t.role, t.project_ids_json, t.expires_at, u.name, u.status, "
        "COALESCE(t.tenant_id, '') "
        "FROM api_token t JOIN app_user u ON u.id = t.user_id "
        "WHERE t.token_hash = ? AND t.revoked_at = '' LIMIT 1");
    stmt.bind(1, token_hash(token));
    if (!stmt.step()) return fail(401, "令牌无效或已撤销", "ACC-401-001");

    AuthContext ctx;
    // 令牌 → 租户：api_token.tenant_id（历史行/空值一律 T-DEFAULT）
    ctx.tenant_id = stmt.text(7).empty() ? std::string(ahtenant::kDefaultTenantId)
                                         : stmt.text(7);
    ctx.token_id = stmt.text(0);
    ctx.user_id = stmt.text(1);
    ctx.role = stmt.text(2);
    const std::string expires_at = stmt.text(4);
    ctx.name = stmt.text(5);
    const std::string status = stmt.text(6);
    ctx.ok = true;

    if (!expires_at.empty() && expires_at <= ah::now_iso8601()) {
      return fail(401, "令牌已过期，请重新登录", "ACC-401-003");
    }
    if (status != "active") {
      return fail(403, "账号已禁用", "ACC-403-001");
    }

    const std::string projects_json = stmt.text(3);
    if (!projects_json.empty()) {
      ah::Json parsed;
      std::string err;
      if (ah::parse_json(projects_json, parsed, err) && parsed.is_array()) {
        for (const auto& item : parsed.array_value) {
          if (item.is_string()) ctx.projects.push_back(item.string_value);
        }
      }
    }
    // 租户边界（第二层，deny-by-default）：
    //   项目可见性 = 该项目属于当前租户范围 ∩ 令牌/成员授予的项目。
    //   ctx.projects 在这里就收敛掉，后续 api_*.cpp 的白名单判断不会再看到别的租户项目。
    //   空范围 → 空项目列表（不会因为"空"而放行，见 tenant.h::effective_tenant_scope）。
    const std::vector<std::string> tenant_scope = ahtenant::effective_tenant_scope(
        ctx.user_id, ctx.tenant_id, ctx.role == "admin");
    ctx.projects = ahtenant::narrow_projects(ctx.projects, tenant_scope);
    // 租户成员对本租户内的项目可见（"项目属于我的租户即可见"）；
    // 无 tenant_member 关系的存量账号保持原有 project_ids/project_member 语义。
    if (ctx.role != "admin" && !ahtenant::active_tenant_ids(ctx.user_id).empty()) {
      for (const auto& pid : ahtenant::projects_in_tenants(tenant_scope)) {
        bool seen = false;
        for (const auto& p : ctx.projects) {
          if (p == pid) {
            seen = true;
            break;
          }
        }
        if (!seen) ctx.projects.push_back(pid);
      }
    }
    return ctx;
  } catch (const std::exception& e) {
    return fail(500, std::string("鉴权失败：") + e.what(), "ACC-500-001");
  }
}

bool has_role(const AuthContext& ctx, const std::vector<std::string>& roles) {
  if (!ctx.ok) return false;
  return std::find(roles.begin(), roles.end(), ctx.role) != roles.end();
}

bool in_project(const AuthContext& ctx, const std::string& project_id) {
  if (!ctx.ok) return false;
  // 平台管理员：显式全项目（唯一例外），其余角色一律按 project 白名单
  if (ctx.role == "admin") return true;
  // deny-by-default：未授权任何项目 → 拒绝（原实现返回 true 是越权漏洞）
  if (ctx.projects.empty()) return false;
  for (const auto& p : ctx.projects) {
    if (p == "*") return true;   // 显式通配（仅限受控发放）
    if (p == project_id) return true;
  }
  return false;
}

}  // namespace auth
