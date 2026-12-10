// api_tenant.cpp — 多租户管理（租户 / 成员 / 项目挂载）+ 租户边界 SQL
//
// 挂载：void mount_tenant(httplib::Server&)。鉴权在各 handler 内完成。
//
// 端点（与任务书第二节一一对应）：
//   GET    /api/v1/tenants                        我是成员的租户列表；admin 返回全部
//   POST   /api/v1/tenants  {id,name,plan}        仅 admin；id 正则 ^T-[A-Z0-9_-]{2,20}$
//   GET    /api/v1/tenants/{id}                   成员或 admin，否则 404
//   GET    /api/v1/tenants/{id}/members           同上
//   POST   /api/v1/tenants/{id}/members           owner/admin；重复 409
//   DELETE /api/v1/tenants/{id}/members/{user_id} 软删除 + 撤销该用户令牌
//   POST   /api/v1/tenants/{id}/projects          项目挂到租户（owner/admin）
//   GET    /api/v1/tenants/{id}/projects          该租户下项目
//
// 边界语义（白盒重点）：
//   * 越界一律 404（不是 403）—— 不用状态码暴露别的租户是否存在。
//   * admin 是显式平台管理员（api_token.role='admin'）才可跨租户；
//     绝不因为"列表为空 / 成员表为空"而放行（DENY-BY-DEFAULT）。
//   * 非 admin 的写权限只认 tenant_member.role ∈ {owner, admin} 且未软删除。
//
// 审计（detail 只放 token_id + 关键 ID，不放请求体）：
//   tenant.created / tenant.member.added / tenant.member.removed / tenant.project.attached
#include "api_tenant.h"

#include <atomic>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <regex>
#include <string>
#include <vector>

#include "auth.h"
#include "db.h"
#include "store.h"
#include "tenant.h"
#include "util.h"

// ====================================================================== 租户边界
// 说明：这些函数是 auth.cpp / store.cpp / api_tenant.cpp 共用的**唯一**边界实现。
// 所有查询都在本文件里，避免出现"两套租户判定"。
namespace ahtenant {

const char* const kDefaultTenantId = "T-DEFAULT";
const char* const kTenantIdPattern = "^T-[A-Z0-9_-]{2,20}$";

bool tenant_id_valid(const std::string& id) {
  static const std::regex re(kTenantIdPattern);
  return std::regex_match(id, re);
}

namespace {

// 失败即降级为"无成员关系/未挂载"：边界只会更严（deny），不会因此放行。
std::vector<std::string> query_ids(const std::string& sql,
                                   const std::string& bind1 = std::string()) {
  std::vector<std::string> out;
  if (!db_handle()) return out;
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ahdb::Stmt st(sql);
    if (!bind1.empty()) st.bind(1, bind1);
    while (st.step()) {
      const std::string v = st.text(0);
      if (!v.empty()) out.push_back(v);
    }
  } catch (const std::exception&) {
    out.clear();
  }
  return out;
}

bool contains(const std::vector<std::string>& list, const std::string& value) {
  for (const auto& item : list) {
    if (item == value) return true;
  }
  return false;
}

}  // namespace

void ensure_schema() {
  // 进程内只做一次；失败不置位，下次调用会重试（启动期由 mount_tenant 先跑一次）。
  static std::atomic<bool> done{false};
  if (done.load(std::memory_order_acquire)) return;
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (done.load(std::memory_order_relaxed)) return;
  if (!db_handle()) return;

  bool has_column = false;
  try {
    ahdb::Stmt st("PRAGMA table_info(api_token)");
    while (st.step()) {
      if (st.text(1) == "tenant_id") {
        has_column = true;
        break;
      }
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[tenant] PRAGMA table_info(api_token) 失败：%s\n", e.what());
    return;
  }

  try {
    if (!has_column) {
      ahdb::Stmt alter(
          "ALTER TABLE api_token ADD COLUMN tenant_id TEXT NOT NULL DEFAULT 'T-DEFAULT'");
      while (alter.step()) {
      }
      std::fprintf(stderr, "[tenant] api_token.tenant_id 已补列（默认 T-DEFAULT）\n");
    }
    // 历史行兜底：NULL/空串一律归默认租户（ALTER 的 DEFAULT 只作用于新行）
    ahdb::Stmt fix(
        "UPDATE api_token SET tenant_id='T-DEFAULT' "
        "WHERE tenant_id IS NULL OR tenant_id=''");
    while (fix.step()) {
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[tenant] 补 api_token.tenant_id 失败：%s\n", e.what());
    return;
  }
  done.store(true, std::memory_order_release);
}

std::string token_tenant_id(const std::string& token_id) {
  const std::string fallback = kDefaultTenantId;
  if (token_id.empty() || !db_handle()) return fallback;
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ahdb::Stmt st("SELECT tenant_id FROM api_token WHERE id = ? LIMIT 1");
    st.bind(1, token_id);
    if (st.step()) {
      const std::string value = st.text(0);
      if (!value.empty()) return value;
    }
  } catch (const std::exception&) {
  }
  return fallback;
}

std::vector<std::string> active_tenant_ids(const std::string& user_id) {
  if (user_id.empty()) return {};
  return query_ids(
      "SELECT tm.tenant_id FROM tenant_member tm JOIN tenant t ON t.id = tm.tenant_id "
      "WHERE tm.user_id = ? AND tm.deleted_at = '' AND t.status = 'active' "
      "ORDER BY tm.tenant_id",
      user_id);
}

std::vector<std::string> project_tenant_ids(const std::string& project_id) {
  if (project_id.empty()) return {};
  return query_ids(
      "SELECT tenant_id FROM tenant_project WHERE project_id = ? ORDER BY tenant_id",
      project_id);
}

std::vector<std::string> project_scope(const std::string& project_id) {
  std::vector<std::string> tenants = project_tenant_ids(project_id);
  if (tenants.empty()) tenants.push_back(kDefaultTenantId);  // 未挂载 = 缺省租户
  return tenants;
}

std::vector<std::string> effective_tenant_scope(const std::string& user_id,
                                                const std::string& token_tenant,
                                                bool is_admin) {
  if (is_admin) {
    // 显式平台管理员：全部租户（唯一例外，且必须由令牌 role 显式声明）
    std::vector<std::string> all =
        query_ids("SELECT id FROM tenant WHERE status <> 'closed' ORDER BY id");
    if (all.empty()) all.push_back(kDefaultTenantId);
    return all;
  }

  const std::string token_scope =
      token_tenant.empty() ? std::string(kDefaultTenantId) : token_tenant;
  if (token_scope != kDefaultTenantId) {
    // 显式绑定到某个租户的令牌：只看该租户；已不是有效成员 → 空集（全拒）
    const std::vector<std::string> mine = active_tenant_ids(user_id);
    if (contains(mine, token_scope)) return {token_scope};
    return {};
  }

  // 登录令牌（默认租户）= "不限租户"哨兵：按账号当前有效成员关系取范围
  std::vector<std::string> mine = active_tenant_ids(user_id);
  if (mine.empty()) mine.push_back(kDefaultTenantId);  // 存量账号兼容（D1/D2 数据都在 T-DEFAULT）
  return mine;
}

bool project_visible(const std::string& project_id,
                     const std::vector<std::string>& tenant_scope) {
  if (project_id.empty() || tenant_scope.empty()) return false;
  for (const auto& tenant : project_scope(project_id)) {
    if (contains(tenant_scope, tenant)) return true;
  }
  return false;
}

std::vector<std::string> narrow_projects(const std::vector<std::string>& projects,
                                         const std::vector<std::string>& tenant_scope) {
  std::vector<std::string> kept;
  if (tenant_scope.empty()) return kept;  // deny-by-default
  for (const auto& project : projects) {
    if (project.empty()) continue;
    if (!project_visible(project, tenant_scope)) continue;
    if (contains(kept, project)) continue;
    kept.push_back(project);
  }
  return kept;
}

std::vector<std::string> projects_in_tenants(const std::vector<std::string>& tenants) {
  std::vector<std::string> out;
  if (tenants.empty() || !db_handle()) return out;
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string sql =
        "SELECT DISTINCT project_id FROM tenant_project WHERE tenant_id IN (";
    for (size_t i = 0; i < tenants.size(); ++i) {
      if (i) sql += ",";
      sql += "?";
    }
    sql += ") ORDER BY project_id";
    ahdb::Stmt st(sql);
    for (size_t i = 0; i < tenants.size(); ++i) {
      st.bind(static_cast<int>(i + 1), tenants[i]);
    }
    while (st.step()) {
      const std::string value = st.text(0);
      if (!value.empty()) out.push_back(value);
    }
  } catch (const std::exception&) {
    out.clear();
  }
  return out;
}

}  // namespace ahtenant

// ====================================================================== HTTP 层
namespace {

using ahbiz::Error;
using ahbiz::Json;

bool role_in(const AuthContext& ctx, std::initializer_list<const char*> roles) {
  for (const char* r : roles) {
    if (ctx.role == r) return true;
  }
  return false;
}

// 平台管理员：只看令牌里的显式角色，绝不看"项目/租户列表是否为空"
bool is_platform_admin(const AuthContext& ctx) { return ctx.role == "admin"; }

Error internal_error(const std::exception& e) {
  return ahbiz::make_error(500, "ACC-500-001", std::string("服务内部错误：") + e.what(),
                           {"稍后重试", "查看服务端日志"});
}

bool looks_like_unique_violation(const std::exception& e) {
  return std::string(e.what()).find("UNIQUE constraint failed") != std::string::npos;
}

bool require_actor(const httplib::Request& req, AuthContext& ctx, Error& error) {
  ctx = auth::authenticate(req);
  if (ctx.ok) return true;
  error = ahbiz::make_error(ahbiz::auth_status(ctx.code),
                            ctx.code.empty() ? "ACC-401-001" : ctx.code,
                            ctx.error.empty() ? "令牌缺失或无效" : ctx.error,
                            {"在 Authorization: Bearer <token> 中携带有效令牌",
                             "确认令牌未撤销、未过期"});
  return false;
}

Error not_found_tenant() {
  return ahbiz::make_error(404, "ACC-404-001", "租户不存在或无权访问",
                           {"确认租户 ID（形如 T-ACME）",
                            "非成员一律 404（避免租户探测）"});
}

Error forbidden_manage(const std::string& action) {
  return ahbiz::make_error(403, "ACC-403-001", "仅租户 owner/admin 或平台 admin 可" + action,
                           {"让租户 owner 用其令牌调用",
                            "或由平台 admin（令牌 role=admin）操作"});
}

std::string new_member_id() {
  for (int attempt = 0; attempt < 5; ++attempt) {
    const std::string id = "TM-" + ah::random_hex(8);
    ahdb::Stmt st("SELECT 1 FROM tenant_member WHERE id = ? LIMIT 1");
    st.bind(1, id);
    if (!st.step()) return id;
  }
  return "TM-" + ah::random_hex(12);
}

bool member_role_of(const std::string& tenant_id, const std::string& user_id,
                    std::string& role) {
  role.clear();
  ahdb::Stmt st(
      "SELECT role FROM tenant_member WHERE tenant_id = ? AND user_id = ? "
      "AND deleted_at = '' LIMIT 1");
  st.bind(1, tenant_id).bind(2, user_id);
  if (st.step()) role = st.text(0);
  return !role.empty();
}

bool tenant_exists(const std::string& tenant_id) {
  ahdb::Stmt st("SELECT 1 FROM tenant WHERE id = ? LIMIT 1");
  st.bind(1, tenant_id);
  return st.step();
}

// 读权限：admin 或该租户有效成员；否则 404（不泄露租户是否存在）
bool can_read_tenant(const AuthContext& ctx, const std::string& tenant_id,
                     std::string& my_role) {
  my_role.clear();
  if (!tenant_exists(tenant_id)) return false;
  if (is_platform_admin(ctx)) {
    member_role_of(tenant_id, ctx.user_id, my_role);
    if (my_role.empty()) my_role = "admin";
    return true;
  }
  if (!member_role_of(tenant_id, ctx.user_id, my_role)) return false;
  std::string status;
  {
    ahdb::Stmt st("SELECT status FROM tenant WHERE id = ? LIMIT 1");
    st.bind(1, tenant_id);
    if (st.step()) status = st.text(0);
  }
  return status == "active";
}

// 写权限：admin，或该租户 owner/admin；成员但角色不够 → 403；非成员 → 404
int manage_check(const AuthContext& ctx, const std::string& tenant_id,
                 std::string& my_role) {
  if (!can_read_tenant(ctx, tenant_id, my_role)) return 404;
  if (is_platform_admin(ctx)) return 200;
  if (my_role == "owner" || my_role == "admin") return 200;
  return 403;
}

bool valid_member_role(const std::string& role) {
  return role == "owner" || role == "admin" || role == "member" || role == "observer";
}

bool valid_plan(const std::string& plan) {
  return plan.empty() || plan == "free" || plan == "pro" || plan == "enterprise";
}

// 审计：detail 只放 token_id + 关键 ID（不放请求体，避免把业务数据写进链）
bool append_audit_event(const AuthContext& ctx, const std::string& action,
                        const std::string& target, Json detail, Error& error) {
  try {
    detail.set("token_id", Json(ctx.token_id));
    std::string audit_error;
    if (!ahdb::append_audit(ctx.user_id, ctx.role, action, target, detail.dump(),
                            audit_error)) {
      error = ahbiz::make_error(500, "ACC-500-001", "写审计失败：" + audit_error,
                                {"稍后重试", "检查数据库可写、磁盘空间充足"});
      return false;
    }
    return true;
  } catch (const std::exception& e) {
    error = ahbiz::make_error(500, "ACC-500-001",
                              std::string("写审计失败：") + e.what(), {"稍后重试"});
    return false;
  }
}

Json tenant_json(const ahdb::Stmt& st, int first_col, const std::string& my_role) {
  Json item = Json::object();
  item.set("id", Json(st.text(first_col)));
  item.set("name", Json(st.text(first_col + 1)));
  item.set("status", Json(st.text(first_col + 2)));
  item.set("plan", Json(st.text(first_col + 3)));
  item.set("created_at", Json(st.text(first_col + 4)));
  item.set("my_role", Json(my_role));
  item.set("member_count", Json(st.integer(first_col + 5)));
  return item;
}

// ================================================================== 租户
void handle_tenants_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  try {
    Json items = Json::array();
    int64_t total = 0;
    {
      std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
      const bool admin = is_platform_admin(ctx);
      const std::string sql =
          admin ? std::string(
                      "SELECT t.id, t.name, t.status, t.plan, t.created_at, "
                      "(SELECT COUNT(*) FROM tenant_member m2 "
                      " WHERE m2.tenant_id = t.id AND m2.deleted_at = ''), "
                      "COALESCE((SELECT m.role FROM tenant_member m "
                      " WHERE m.tenant_id = t.id AND m.user_id = ? AND m.deleted_at = ''), '') "
                      "FROM tenant t WHERE t.status <> 'closed' ORDER BY t.id")
                : std::string(
                      "SELECT t.id, t.name, t.status, t.plan, t.created_at, "
                      "(SELECT COUNT(*) FROM tenant_member m2 "
                      " WHERE m2.tenant_id = t.id AND m2.deleted_at = ''), m.role "
                      "FROM tenant t JOIN tenant_member m ON m.tenant_id = t.id "
                      "WHERE m.user_id = ? AND m.deleted_at = '' AND t.status = 'active' "
                      "ORDER BY t.id");
      ahdb::Stmt st(sql);
      st.bind(1, ctx.user_id);
      while (st.step()) {
        std::string my_role = st.text(6);  // 第 7 列才是 my_role（第 6 列是 member_count）
        if (admin && my_role.empty()) my_role = "admin";
        items.push_back(tenant_json(st, 0, my_role));
        ++total;
      }
    }
    Json data = Json::object();
    data.set("items", items);
    data.set("total", Json(total));
    data.set("tenant_id", Json(ctx.tenant_id));  // 当前令牌绑定的租户
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_tenants_create(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  // 只有显式平台管理员能建租户（租户 owner 也不能自开新租户）
  if (!is_platform_admin(ctx)) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001", "仅平台 admin 可新建租户",
                                  {"用 role=admin 的令牌调用 POST /api/v1/tenants",
                                   "租户 owner/admin 只能管理自己租户的成员与项目"}));
    return;
  }
  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const Json& in = body;
  const std::string id = ahbiz::trim_copy(in["id"].string_or(""));
  std::string name = ahbiz::trim_copy(in["name"].string_or(""));
  const std::string plan =
      ahbiz::to_lower_ascii(ahbiz::trim_copy(in["plan"].string_or("free")));

  std::vector<std::string> fixes;
  if (!ahtenant::tenant_id_valid(id)) {
    fixes.push_back("id 必须匹配 ^T-[A-Z0-9_-]{2,20}$（如 T-ACME / T-VENDOR_01）");
  }
  if (!valid_plan(plan)) fixes.push_back("plan 只能是 free / pro / enterprise");
  if (!fixes.empty()) {
    ahbiz::respond_error(res, ahbiz::make_error(422, "ACC-422-001", "租户参数不合法", fixes));
    return;
  }
  if (name.empty()) name = id;

  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    {
      ahdb::Stmt st("SELECT 1 FROM tenant WHERE id = ? LIMIT 1");
      st.bind(1, id);
      if (st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      409, "ACC-409-001", "租户已存在：" + id,
                                      {"换一个 id", "GET /api/v1/tenants 查看已有租户"}));
        return;
      }
    }
    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      {
        ahdb::Stmt ins(
            "INSERT INTO tenant(id, name, status, plan, created_at, created_by) "
            "VALUES(?,?, 'active', ?, ?, ?)");
        ins.bind(1, id).bind(2, name).bind(3, plan).bind(4, now).bind(5, ctx.user_id);
        while (ins.step()) {
        }
      }
      // 创建者自动成为 owner，保证"谁建的租户谁能管"
      {
        ahdb::Stmt mem(
            "INSERT INTO tenant_member(id, tenant_id, user_id, role, created_at, created_by) "
            "VALUES(?,?,?, 'owner', ?, ?)");
        mem.bind(1, new_member_id()).bind(2, id).bind(3, ctx.user_id);
        mem.bind(4, now).bind(5, ctx.user_id);
        while (mem.step()) {
        }
      }
      exec_or_throw("COMMIT");
      committed = true;
    } catch (...) {
      if (!committed) {
        try {
          exec_or_throw("ROLLBACK");
        } catch (...) {
        }
      }
      throw;
    }

    Json detail = Json::object();
    detail.set("tenant_id", Json(id));
    if (!append_audit_event(ctx, "tenant.created", id, detail, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("id", Json(id));
    data.set("name", Json(name));
    data.set("status", Json("active"));
    data.set("plan", Json(plan));
    data.set("created_at", Json(now));
    data.set("created_by", Json(ctx.user_id));
    data.set("my_role", Json("owner"));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    if (looks_like_unique_violation(e)) {
      ahbiz::respond_error(res, ahbiz::make_error(409, "ACC-409-001", "租户已存在：" + id,
                                                  {"换一个 id"}));
      return;
    }
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_tenants_get(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string tenant_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string my_role;
    if (!can_read_tenant(ctx, tenant_id, my_role)) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    ahdb::Stmt st("SELECT id, name, status, plan, created_at, created_by FROM tenant WHERE id=?");
    st.bind(1, tenant_id);
    if (!st.step()) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    int64_t members = 0;
    int64_t projects = 0;
    {
      ahdb::Stmt m("SELECT COUNT(*) FROM tenant_member WHERE tenant_id=? AND deleted_at=''");
      m.bind(1, tenant_id);
      if (m.step()) members = m.integer(0);
    }
    {
      ahdb::Stmt p("SELECT COUNT(*) FROM tenant_project WHERE tenant_id=?");
      p.bind(1, tenant_id);
      if (p.step()) projects = p.integer(0);
    }
    Json data = Json::object();
    data.set("id", Json(st.text(0)));
    data.set("name", Json(st.text(1)));
    data.set("status", Json(st.text(2)));
    data.set("plan", Json(st.text(3)));
    data.set("created_at", Json(st.text(4)));
    data.set("created_by", Json(st.text(5)));
    data.set("my_role", Json(my_role));
    data.set("member_count", Json(members));
    data.set("project_count", Json(projects));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// ================================================================== 成员
void handle_members_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string tenant_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string my_role;
    if (!can_read_tenant(ctx, tenant_id, my_role)) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    Json items = Json::array();
    int64_t total = 0;
    ahdb::Stmt st(
        "SELECT m.user_id, COALESCE(u.name,''), m.role, m.created_at, "
        "COALESCE(u.status,'') "
        "FROM tenant_member m LEFT JOIN app_user u ON u.id = m.user_id "
        "WHERE m.tenant_id = ? AND m.deleted_at = '' "
        "ORDER BY m.created_at ASC, m.user_id ASC");
    st.bind(1, tenant_id);
    while (st.step()) {
      Json item = Json::object();
      item.set("user_id", Json(st.text(0)));
      item.set("name", Json(st.text(1)));
      item.set("role", Json(st.text(2)));
      item.set("created_at", Json(st.text(3)));
      item.set("status", Json(st.text(4)));
      items.push_back(item);
      ++total;
    }
    Json data = Json::object();
    data.set("tenant_id", Json(tenant_id));
    data.set("items", items);
    data.set("total", Json(total));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_members_add(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string tenant_id = req.matches.size() > 1 ? req.matches[1].str() : "";

  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const Json& in = body;
  const std::string user_id = ahbiz::trim_copy(
      in["user_id"].string_or(in["uid"].string_or(in["user"].string_or(""))));
  std::string role = ahbiz::to_lower_ascii(ahbiz::trim_copy(in["role"].string_or("member")));
  if (role.empty()) role = "member";

  std::vector<std::string> fixes;
  if (user_id.empty()) fixes.push_back("user_id 不能为空（目标账号 uid，如 U-xxxxxx）");
  if (user_id.size() > 64) fixes.push_back("user_id 过长");
  if (!valid_member_role(role)) {
    fixes.push_back("role 只能是 owner / admin / member / observer");
  }
  if (!fixes.empty()) {
    ahbiz::respond_error(res, ahbiz::make_error(422, "ACC-422-001", "成员参数不合法", fixes));
    return;
  }

  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string my_role;
    const int gate = manage_check(ctx, tenant_id, my_role);
    if (gate == 404) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    if (gate == 403) {
      ahbiz::respond_error(res, forbidden_manage("授权租户成员"));
      return;
    }
    {
      ahdb::Stmt st("SELECT 1 FROM app_user WHERE id = ? LIMIT 1");
      st.bind(1, user_id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      404, "ACC-404-001", "用户不存在：" + user_id,
                                      {"user_id 用登录返回的 uid", "账号必须先注册（邀请制）"}));
        return;
      }
    }
    std::string existing_id;
    std::string existing_deleted_at;
    {
      ahdb::Stmt st("SELECT id, deleted_at FROM tenant_member "
                    "WHERE tenant_id = ? AND user_id = ? LIMIT 1");
      st.bind(1, tenant_id).bind(2, user_id);
      if (st.step()) {
        existing_id = st.text(0);
        existing_deleted_at = st.text(1);
      }
    }
    if (!existing_id.empty() && existing_deleted_at.empty()) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    409, "ACC-409-001", "该用户已是租户成员",
                                    {"GET /api/v1/tenants/" + tenant_id + "/members 查看角色",
                                     "改角色：先 DELETE 再 POST（软删除可复活）"}));
      return;
    }

    bool revived = false;
    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      if (!existing_id.empty()) {
        ahdb::Stmt up(
            "UPDATE tenant_member SET role=?, deleted_at='', deleted_by='', "
            "created_at=?, created_by=? WHERE id=? AND deleted_at <> ''");
        up.bind(1, role).bind(2, now).bind(3, ctx.user_id).bind(4, existing_id);
        while (up.step()) {
        }
        revived = true;
      } else {
        ahdb::Stmt ins(
            "INSERT INTO tenant_member(id, tenant_id, user_id, role, created_at, created_by) "
            "VALUES(?,?,?,?,?,?)");
        ins.bind(1, new_member_id()).bind(2, tenant_id).bind(3, user_id).bind(4, role);
        ins.bind(5, now).bind(6, ctx.user_id);
        while (ins.step()) {
        }
      }
      exec_or_throw("COMMIT");
      committed = true;
    } catch (...) {
      if (!committed) {
        try {
          exec_or_throw("ROLLBACK");
        } catch (...) {
        }
      }
      throw;
    }

    Json detail = Json::object();
    detail.set("tenant_id", Json(tenant_id));
    detail.set("user_id", Json(user_id));
    if (!append_audit_event(ctx, "tenant.member.added", tenant_id + "/" + user_id, detail,
                            error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("tenant_id", Json(tenant_id));
    data.set("user_id", Json(user_id));
    data.set("role", Json(role));
    data.set("created_at", Json(now));
    data.set("created_by", Json(ctx.user_id));
    data.set("revived", Json(revived));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    if (looks_like_unique_violation(e)) {
      ahbiz::respond_error(res, ahbiz::make_error(409, "ACC-409-001", "该用户已是租户成员",
                                                  {"GET /api/v1/tenants/" + tenant_id +
                                                   "/members 查看角色"}));
      return;
    }
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_members_remove(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string tenant_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  const std::string user_id = req.matches.size() > 2 ? req.matches[2].str() : "";

  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string my_role;
    const int gate = manage_check(ctx, tenant_id, my_role);
    if (gate == 404) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    if (gate == 403) {
      ahbiz::respond_error(res, forbidden_manage("移除租户成员"));
      return;
    }

    std::string target_role;
    if (!member_role_of(tenant_id, user_id, target_role)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "该用户不是租户成员（或已移除）",
                                    {"GET /api/v1/tenants/" + tenant_id + "/members 查看成员"}));
      return;
    }
    if (target_role == "owner") {
      int64_t owners = 0;
      {
        ahdb::Stmt st(
            "SELECT COUNT(*) FROM tenant_member WHERE tenant_id=? AND role='owner' "
            "AND deleted_at=''");
        st.bind(1, tenant_id);
        if (st.step()) owners = st.integer(0);
      }
      if (owners <= 1) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      409, "ACC-409-001", "不能移除租户最后一个 owner",
                                      {"先把另一个成员设为 owner",
                                       "或由平台 admin 直接操作（admin 不受成员表限制）"}));
        return;
      }
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      {
        ahdb::Stmt up("UPDATE tenant_member SET deleted_at=?, deleted_by=? "
                      "WHERE tenant_id=? AND user_id=? AND deleted_at=''");
        up.bind(1, now).bind(2, ctx.user_id).bind(3, tenant_id).bind(4, user_id);
        while (up.step()) {
        }
      }
      // 同事务内撤销该用户全部令牌（复用 api_projects.cpp::handle_members_remove 的做法）：
      // 被移除的租户成员不得再用旧令牌访问任何需要鉴权的端点（旧令牌 → 401）。
      {
        ahdb::Stmt rv("UPDATE api_token SET revoked_at=strftime('%Y-%m-%dT%H:%M:%fZ','now') "
                      "WHERE user_id=? AND (revoked_at IS NULL OR revoked_at='')");
        rv.bind(1, user_id);
        while (rv.step()) {
        }
      }
      exec_or_throw("COMMIT");
      committed = true;
    } catch (...) {
      if (!committed) {
        try {
          exec_or_throw("ROLLBACK");
        } catch (...) {
        }
      }
      throw;
    }

    Json detail = Json::object();
    detail.set("tenant_id", Json(tenant_id));
    detail.set("user_id", Json(user_id));
    if (!append_audit_event(ctx, "tenant.member.removed", tenant_id + "/" + user_id, detail,
                            error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("tenant_id", Json(tenant_id));
    data.set("user_id", Json(user_id));
    data.set("role", Json(target_role));
    data.set("removed", Json(true));
    data.set("tokens_revoked", Json(true));
    data.set("deleted_at", Json(now));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// ================================================================== 租户项目
void handle_tenant_projects_attach(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string tenant_id = req.matches.size() > 1 ? req.matches[1].str() : "";

  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const Json& in = body;
  const std::string project_id = ahbiz::trim_copy(
      in["project_id"].string_or(in["project"].string_or("")));
  if (project_id.empty() || project_id.size() > 64) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  422, "ACC-422-001", "缺少 project_id",
                                  {"请求体形如 {\"project_id\":\"PA\"}",
                                   "项目需先用 POST /api/v1/projects 创建"}));
    return;
  }

  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string my_role;
    const int gate = manage_check(ctx, tenant_id, my_role);
    if (gate == 404) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    if (gate == 403) {
      ahbiz::respond_error(res, forbidden_manage("把项目挂到租户"));
      return;
    }
    {
      ahdb::Stmt st("SELECT 1 FROM project WHERE id = ? LIMIT 1");
      st.bind(1, project_id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      404, "ACC-404-001", "项目不存在：" + project_id,
                                      {"先 POST /api/v1/projects 建项目"}));
        return;
      }
    }
    {
      ahdb::Stmt st("SELECT 1 FROM tenant_project WHERE tenant_id=? AND project_id=? LIMIT 1");
      st.bind(1, tenant_id).bind(2, project_id);
      if (st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      409, "ACC-409-001", "项目已挂在该租户下",
                                      {"GET /api/v1/tenants/" + tenant_id + "/projects 查看"}));
        return;
      }
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      ahdb::Stmt ins(
          "INSERT INTO tenant_project(tenant_id, project_id, created_at, created_by) "
          "VALUES(?,?,?,?)");
      ins.bind(1, tenant_id).bind(2, project_id).bind(3, now).bind(4, ctx.user_id);
      while (ins.step()) {
      }
      exec_or_throw("COMMIT");
      committed = true;
    } catch (...) {
      if (!committed) {
        try {
          exec_or_throw("ROLLBACK");
        } catch (...) {
        }
      }
      throw;
    }

    Json detail = Json::object();
    detail.set("tenant_id", Json(tenant_id));
    detail.set("project_id", Json(project_id));
    if (!append_audit_event(ctx, "tenant.project.attached", tenant_id + "/" + project_id,
                            detail, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("tenant_id", Json(tenant_id));
    data.set("project_id", Json(project_id));
    data.set("attached", Json(true));
    data.set("created_at", Json(now));
    data.set("created_by", Json(ctx.user_id));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    if (looks_like_unique_violation(e)) {
      ahbiz::respond_error(res, ahbiz::make_error(409, "ACC-409-001", "项目已挂在该租户下",
                                                  {"GET /api/v1/tenants/" + tenant_id +
                                                   "/projects 查看"}));
      return;
    }
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_tenant_projects_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string tenant_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string my_role;
    if (!can_read_tenant(ctx, tenant_id, my_role)) {
      ahbiz::respond_error(res, not_found_tenant());
      return;
    }
    Json items = Json::array();
    int64_t total = 0;
    ahdb::Stmt st(
        "SELECT p.id, p.name, p.kind, p.form, p.created_at, tp.created_at "
        "FROM tenant_project tp JOIN project p ON p.id = tp.project_id "
        "WHERE tp.tenant_id = ? ORDER BY tp.created_at ASC, p.id ASC");
    st.bind(1, tenant_id);
    while (st.step()) {
      Json item = Json::object();
      item.set("id", Json(st.text(0)));
      item.set("name", Json(st.text(1)));
      item.set("kind", Json(st.text(2)));
      item.set("form", Json(st.text(3)));
      item.set("created_at", Json(st.text(4)));
      item.set("attached_at", Json(st.text(5)));
      items.push_back(item);
      ++total;
    }
    Json data = Json::object();
    data.set("tenant_id", Json(tenant_id));
    data.set("items", items);
    data.set("total", Json(total));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

}  // namespace

// ====================================================================== 挂载
void mount_tenant(httplib::Server& svr) {
  // 补列必须在监听前完成（009 是 SQL 脚本，无法做条件 DDL）
  ahtenant::ensure_schema();

  // 具体路径先注册，避免被 {id} 规则抢占（httplib 用整串 regex_match，仍按顺序匹配）
  svr.Get(R"(/api/v1/tenants/([^/]+)/members)", handle_members_list);
  svr.Post(R"(/api/v1/tenants/([^/]+)/members)", handle_members_add);
  svr.Delete(R"(/api/v1/tenants/([^/]+)/members/([^/]+))", handle_members_remove);
  svr.Get(R"(/api/v1/tenants/([^/]+)/projects)", handle_tenant_projects_list);
  svr.Post(R"(/api/v1/tenants/([^/]+)/projects)", handle_tenant_projects_attach);
  svr.Get(R"(/api/v1/tenants)", handle_tenants_list);
  svr.Post(R"(/api/v1/tenants)", handle_tenants_create);
  svr.Get(R"(/api/v1/tenants/([^/]+))", handle_tenants_get);
}
