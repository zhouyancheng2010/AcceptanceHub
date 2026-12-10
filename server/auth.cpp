// auth.cpp — Bearer 令牌校验（token 只存 sha256，可撤销、可过期）
#include "auth.h"

#include <algorithm>
#include <stdexcept>

#include "db.h"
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

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ahdb::Stmt stmt(
        "SELECT t.id, t.user_id, t.role, t.project_ids_json, t.expires_at, u.name, u.status "
        "FROM api_token t JOIN app_user u ON u.id = t.user_id "
        "WHERE t.token_hash = ? AND t.revoked_at = '' LIMIT 1");
    stmt.bind(1, token_hash(token));
    if (!stmt.step()) return fail(401, "令牌无效或已撤销", "ACC-401-001");

    AuthContext ctx;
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
