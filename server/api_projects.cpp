// api_projects.cpp — 项目 / 项目成员（授权）/ 候选版本 API（D2-01 + D2-02）
//
// 挂载：void mount_projects(httplib::Server&)。
//
// 语义（与 docs/API契约_D1_V0.1.md 风格、docs/D2待办_V0.1.md D2-01/D2-02 对齐）：
//   * deny-by-default：非成员访问项目内任何资源一律 404（不返回 403，避免项目探测）。
//     判定 = admin（全项目）| token.project_ids 显式授权 | project_member 有效成员（未软删除）。
//   * 项目与成员授权的写操作仅 admin/qs；候选写操作排除 client（其余角色可写）。
//   * 成员移除是软删除（deleted_at/deleted_by），不物理删除，审计可追。
//   * 列表一律 keyset 游标，禁止 offset（PERF-B14）。
//   * 所有写操作落 audit_event：project.created / member.added / member.removed /
//     candidate.created / candidate.frozen。
//   * 错误体统一 {ok:false,error,code,fixes}，成功体 {ok:true,data}。
#include "api_projects.h"
#include "api_quota.h"
#include "tenant.h"

#include <initializer_list>
#include <regex>
#include <string>
#include <vector>

#include "auth.h"
#include "db.h"
#include "store.h"
#include "util.h"

namespace {

using ahbiz::Error;
using ahbiz::Json;

// 项目 ID：首字母大写，其余大写字母/数字/下划线/连字符，总长 2-16（契约示例 ENG / AC）
constexpr const char* kProjectIdPattern = "^[A-Z][A-Z0-9_-]{1,15}$";
// 候选 ID：C-ENG-200 / c_1.2 之类；限制字符集避免路径与 SQL 歧义
constexpr const char* kCandidateIdPattern = "^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$";

// ------------------------------------------------------------------ 通用小工具
bool project_id_valid(const std::string& id) {
  static const std::regex re(kProjectIdPattern);
  return std::regex_match(id, re);
}

bool candidate_id_valid(const std::string& id) {
  static const std::regex re(kCandidateIdPattern);
  return std::regex_match(id, re);
}

bool role_in(const AuthContext& ctx, std::initializer_list<const char*> roles) {
  for (const char* r : roles) {
    if (ctx.role == r) return true;
  }
  return false;
}

// 项目/成员授权的写权限：仅 admin、qs
bool can_manage_projects(const AuthContext& ctx) {
  return role_in(ctx, {"admin", "qs"});
}

bool member_role_valid(const std::string& role) {
  return role == "owner" || role == "member" || role == "observer";
}

Error internal_error(const std::exception& e) {
  return ahbiz::make_error(500, "ACC-500-001", std::string("服务内部错误：") + e.what(),
                           {"稍后重试", "查看服务端日志（含 SQL 报错信息）"});
}

bool looks_like_unique_violation(const std::exception& e) {
  const std::string what = e.what();
  return what.find("UNIQUE constraint failed") != std::string::npos;
}

// ------------------------------------------------------------------ 鉴权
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

// ------------------------------------------------------------------ 权限判定（deny-by-default）
bool project_exists(const std::string& project_id) {
  ahdb::Stmt st("SELECT 1 FROM project WHERE id = ? LIMIT 1");
  st.bind(1, project_id);
  return st.step();
}

bool is_active_member(const std::string& project_id, const std::string& user_id) {
  ahdb::Stmt st(
      "SELECT 1 FROM project_member "
      "WHERE project_id = ? AND user_id = ? AND deleted_at = '' LIMIT 1");
  st.bind(1, project_id).bind(2, user_id);
  return st.step();
}

// 沿用 auth::in_project 的 D1 语义（admin 全项目、token 内 project_ids 显式授权），
// 叠加 project_member 判断：空 project_ids 的普通账号不再被放行（D2-02 的缺口）。
// 项目是否落在本次请求的租户范围内（多租户边界）。
// 即使存在 project_member 行，跨租户的项目也不得访问（管理端误授权也挡住）。
bool project_in_tenant_scope(const AuthContext& ctx, const std::string& project_id) {
  if (ctx.role == "admin") return true;  // 显式平台管理员可跨租户
  const std::vector<std::string> scope =
      ahtenant::effective_tenant_scope(ctx.user_id, ctx.tenant_id, ctx.role == "admin");
  if (scope.empty()) return false;       // 空范围 = 空集，绝不放行
  const std::vector<std::string> owner = ahtenant::project_scope(project_id);
  for (const auto& t : owner) {
    for (const auto& s : scope) {
      if (t == s) return true;
    }
  }
  return false;
}

bool can_access_project(const AuthContext& ctx, const std::string& project_id) {
  if (project_id.empty()) return false;
  if (!project_exists(project_id)) return false;
  if (ctx.role == "admin") return true;
  if (!project_in_tenant_scope(ctx, project_id)) return false;
  for (const auto& p : ctx.projects) {
    if (p == "*" || p == project_id) return true;
  }
  return is_active_member(project_id, ctx.user_id);
}

// ------------------------------------------------------------------ 游标分页（禁止 offset）
std::string cursor_encode(const std::string& at, const std::string& id) {
  // URL 安全变体：base64 的 '+'/'/' 在查询串里会被当成空格/路径分隔，换成 '-'/'_'
  // （ahbiz::base64_decode 同时接受两种字母表，客户端原样回传即可，无需再转义）。
  std::string encoded = ahbiz::base64_encode(at + "|" + id);
  for (char& c : encoded) {
    if (c == '+') c = '-';
    else if (c == '/') c = '_';
  }
  while (!encoded.empty() && encoded.back() == '=') encoded.pop_back();
  return encoded;
}

bool cursor_decode(const std::string& cursor, std::string& at, std::string& id,
                   Error& error) {
  if (cursor.empty()) return true;
  std::string raw;
  if (!ahbiz::base64_decode(cursor, raw)) {
    error = ahbiz::make_error(400, "ACC-400-001", "cursor 不是合法 base64",
                              {"省略 cursor 从第一页开始"});
    return false;
  }
  const auto pos = raw.rfind('|');
  if (pos == std::string::npos || pos == 0 || pos + 1 >= raw.size()) {
    error = ahbiz::make_error(400, "ACC-400-001", "cursor 内容非法",
                              {"cursor 应为 base64(时间戳 + '|' + id)，取自上一页 next_cursor"});
    return false;
  }
  at = raw.substr(0, pos);
  id = raw.substr(pos + 1);
  return true;
}

int64_t limit_of(const Json& query) {
  int64_t limit = query["limit"].as_int(50);
  if (limit <= 0) limit = 50;
  if (limit > 200) limit = 200;
  return limit;
}

std::string new_member_id() {
  for (int attempt = 0; attempt < 5; ++attempt) {
    std::string id = "PM-" + ah::random_hex(8);
    ahdb::Stmt st("SELECT 1 FROM project_member WHERE id = ? LIMIT 1");
    st.bind(1, id);
    if (!st.step()) return id;
  }
  return "PM-" + ah::random_hex(12);
}

// ------------------------------------------------------------------ 审计（append-only）
bool append_audit_event(const AuthContext& ctx, const std::string& action,
                        const std::string& target, const Json& payload, Error& error) {
  try {
    const std::string payload_text = payload.dump();
    ah::Json raw;
    std::string parse_error;
    if (!ah::parse_json(payload_text, raw, parse_error)) {
      raw = ah::Json::text(payload_text);
    }
    // 与 D1 store.cpp 的 detail 结构一致：token_id + payload_hash + payload
    ah::Json detail = ah::Json::make_object();
    detail.set("token_id", ah::Json::text(ctx.token_id));
    detail.set("payload_hash", ah::Json::text(ah::sha256_hex(payload_text)));
    detail.set("payload", raw);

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

// ------------------------------------------------------------------ 序列化
Json project_from_stmt(const ahdb::Stmt& st, int first_col, const std::string& my_role) {
  Json item = Json::object();
  item.set("id", Json(st.text(first_col)));
  item.set("name", Json(st.text(first_col + 1)));
  item.set("kind", Json(st.text(first_col + 2)));
  item.set("form", Json(st.text(first_col + 3)));
  item.set("created_at", Json(st.text(first_col + 4)));
  item.set("my_role", Json(my_role));
  return item;
}

Json parse_env_json(const std::string& text) {
  Json out;
  std::string err;
  if (!text.empty() && Json::parse(text, out, err)) return out;
  return Json::object();
}

std::string env_json_text(const Json& body) {
  const Json* env = body.find("env");
  if (!env || env->is_null()) return "{}";
  if (env->is_object() || env->is_array()) return env->dump();
  if (env->is_string()) {
    const std::string text = ahbiz::trim_copy(env->as_string());
    if (text.empty()) return "{}";
    // 字符串里如果本身就是 JSON 对象/数组（如 "{}" 或 "{\"os\":\"Win11\"}"），按 JSON 存储
    Json parsed;
    std::string parse_error;
    if (Json::parse(text, parsed, parse_error) &&
        (parsed.is_object() || parsed.is_array())) {
      return parsed.dump();
    }
    Json wrapper = Json::object();
    wrapper.set("note", Json(text));
    return wrapper.dump();
  }
  return env->dump();
}

Json candidate_from_stmt(const ahdb::Stmt& st) {
  // 列顺序：id, project_id, version, sha256, built_at, env_json, status, frozen_at
  const std::string built_at = st.text(4);
  Json item = Json::object();
  item.set("id", Json(st.text(0)));
  item.set("project", Json(st.text(1)));
  item.set("project_id", Json(st.text(1)));
  item.set("version", Json(st.text(2)));
  item.set("sha256", Json(st.text(3)));
  item.set("built_at", Json(built_at));
  // candidate 表（001）没有 created_at 列，且本任务不允许改已有表；
  // 对外同时给 created_at，取同样的值，便于前端统一排序/显示（见实现说明 §五）。
  item.set("created_at", Json(built_at));
  item.set("env", parse_env_json(st.text(5)));
  item.set("status", Json(st.text(6)));
  item.set("frozen_at", Json(st.text(7)));
  return item;
}

// ================================================================== 项目
void handle_projects_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  try {
    const Json query = ahbiz::query_to_json(req, {"cursor", "limit"});
    std::string at;
    std::string last_id;
    if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) {
      ahbiz::respond_error(res, error);
      return;
    }
    const int64_t limit = limit_of(query);

    Json items = Json::array();
    std::string next;
    int64_t total = 0;  // 全量条数（不是本页条数），供 UI 显示"共 N 个"
    {
      std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
      {
        ahdb::Stmt cnt(ctx.role == "admin"
                           ? "SELECT COUNT(*) FROM project"
                           : "SELECT COUNT(*) FROM project_member "
                             "WHERE user_id = ? AND deleted_at = ''");
        if (ctx.role != "admin") cnt.bind(1, ctx.user_id);
        if (cnt.step()) total = cnt.integer(0);
      }
      std::string sql;
      if (ctx.role == "admin") {
        sql =
            "SELECT p.id, p.name, p.kind, p.form, p.created_at, "
            "COALESCE((SELECT m.role FROM project_member m "
            "          WHERE m.project_id = p.id AND m.user_id = ? AND m.deleted_at = ''), '') "
            "FROM project p WHERE 1=1";
        if (!at.empty()) sql += " AND (p.created_at < ? OR (p.created_at = ? AND p.id < ?))";
        sql += " ORDER BY p.created_at DESC, p.id DESC LIMIT ?";
      } else {
        sql =
            "SELECT p.id, p.name, p.kind, p.form, p.created_at, m.role "
            "FROM project p JOIN project_member m ON m.project_id = p.id "
            "WHERE m.user_id = ? AND m.deleted_at = ''";
        if (!at.empty()) sql += " AND (p.created_at < ? OR (p.created_at = ? AND p.id < ?))";
        sql += " ORDER BY p.created_at DESC, p.id DESC LIMIT ?";
      }
      ahdb::Stmt st(sql);
      int idx = 1;
      st.bind(idx++, ctx.user_id);
      if (!at.empty()) {
        st.bind(idx++, at);
        st.bind(idx++, at);
        st.bind(idx++, last_id);
      }
      st.bind(idx++, limit + 1);
      while (st.step()) {
        const std::string my_role =
            ctx.role == "admin" && st.text(5).empty() ? std::string("admin") : st.text(5);
        items.push_back(project_from_stmt(st, 0, my_role));
      }
    }
    const bool has_more = static_cast<int64_t>(items.size()) > limit;
    if (has_more) {
      Json trimmed = Json::array();
      for (int64_t i = 0; i < limit; ++i) trimmed.push_back(items.at(static_cast<size_t>(i)));
      const Json& last = trimmed.at(trimmed.size() - 1);
      next = cursor_encode(last["created_at"].as_string(), last["id"].as_string());
      items = trimmed;
    }

    Json data = Json::object();
    data.set("items", items);
    data.set("next_cursor", Json(next));
    data.set("total", Json(total));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_projects_create(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  if (!can_manage_projects(ctx)) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001", "仅 admin/qs 可新建项目",
                                  {"用 admin 或 qs 令牌调用 POST /api/v1/projects",
                                   "其余角色只能被加入项目"}));
    return;
  }
  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }

  // 只读别名：用 const operator[] 读取（缺键返回静态 null，不会插入键、不会使引用失效）
  const Json& in = body;
  const std::string id = ahbiz::trim_copy(in["id"].string_or(""));
  const std::string name = ahbiz::trim_copy(in["name"].string_or(""));
  const std::string kind = ahbiz::trim_copy(in["kind"].string_or(""));
  const std::string form = ahbiz::trim_copy(in["form"].string_or(""));

  std::vector<std::string> fixes;
  if (id.empty()) {
    fixes.push_back("id 不能为空（如 ENG）");
  } else if (!project_id_valid(id)) {
    fixes.push_back("id 必须匹配 ^[A-Z][A-Z0-9_-]{1,15}$（首字母大写，2-16 位，仅大写字母/数字/_/-）");
    fixes.push_back("非法示例：eng（小写）、EN G（含空格）、E（太短）");
  }
  if (name.empty()) fixes.push_back("name 不能为空（项目显示名）");
  if (name.size() > 128) fixes.push_back("name 最多 128 个字符");
  if (kind.size() > 64) fixes.push_back("kind 最多 64 个字符（如 教育 / 内部工具）");
  if (form.size() > 64) fixes.push_back("form 最多 64 个字符（如 Web / 桌面 / API）");
  if (!fixes.empty()) {
    ahbiz::respond_error(res, ahbiz::make_error(422, "ACC-422-001", "项目参数不合法", fixes));
    return;
  }

  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (project_exists(id)) {
      ahbiz::respond_error(
          res, ahbiz::make_error(409, "ACC-409-001", "项目 ID 已存在：" + id,
                                 {"换一个项目 ID", "GET /api/v1/projects 查看已有项目",
                                  "把成员加进已有项目：POST /api/v1/projects/" + id +
                                      "/members"}));
      return;
    }

    // 配额必须在开事务之前检查（WB2-01）：事务内 return 会残留写事务，
    // 之后所有写操作都会 500（cannot start a transaction within a transaction）
    {
      std::string quota_err;
      if (!check_quota(ctx.tenant_id, "project", 1, quota_err)) {
        ahbiz::Error qerr = ahbiz::make_error(429, "ACC-429-001", quota_err, {});
        ahbiz::respond_error(res, qerr);
        return;
      }
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      {
        ahdb::Stmt ins("INSERT INTO project(id, name, kind, form, created_at) VALUES(?,?,?,?,?)");
        ins.bind(1, id).bind(2, name).bind(3, kind).bind(4, form).bind(5, now);
        while (ins.step()) {
        }
      }
      {
        // 创建者自动成为 owner，保证「谁建的项目谁能看见」（qs 不是 admin）。
        ahdb::Stmt ins(
            "INSERT INTO project_member(id, project_id, user_id, role, created_at, created_by) "
            "VALUES(?,?,?,'owner',?,?)");
        ins.bind(1, new_member_id()).bind(2, id).bind(3, ctx.user_id).bind(4, now);
        ins.bind(5, ctx.user_id);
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

    Json payload = Json::object();
    payload.set("id", Json(id));
    payload.set("name", Json(name));
    payload.set("kind", Json(kind));
    payload.set("form", Json(form));
    payload.set("owner", Json(ctx.user_id));
    if (!append_audit_event(ctx, "project.created", id, payload, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("id", Json(id));
    data.set("name", Json(name));
    data.set("kind", Json(kind));
    data.set("form", Json(form));
    data.set("created_at", Json(now));
    data.set("my_role", Json("owner"));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    if (looks_like_unique_violation(e)) {
      ahbiz::respond_error(res, ahbiz::make_error(409, "ACC-409-001", "项目 ID 已存在：" + id,
                                                  {"换一个项目 ID"}));
      return;
    }
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_projects_get(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!can_access_project(ctx, id)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "项目不存在或无权访问",
                                    {"确认项目 ID（如 ENG）",
                                     "非成员一律 404：请让 admin/qs 用 "
                                     "POST /api/v1/projects/" + id + "/members 授权"}));
      return;
    }

    Json data = Json::object();
    std::string my_role;
    {
      ahdb::Stmt st("SELECT id, name, kind, form, created_at FROM project WHERE id = ?");
      st.bind(1, id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "项目不存在",
                                                    {"确认项目 ID"}));
        return;
      }
      data = project_from_stmt(st, 0, "");
    }
    {
      ahdb::Stmt st("SELECT role FROM project_member WHERE project_id=? AND user_id=? "
                    "AND deleted_at='' LIMIT 1");
      st.bind(1, id).bind(2, ctx.user_id);
      if (st.step()) my_role = st.text(0);
    }
    if (my_role.empty() && ctx.role == "admin") my_role = "admin";
    data.set("my_role", Json(my_role));

    int64_t member_count = 0;
    {
      ahdb::Stmt st("SELECT COUNT(*) FROM project_member WHERE project_id=? AND deleted_at=''");
      st.bind(1, id);
      if (st.step()) member_count = st.integer(0);
    }
    int64_t candidate_count = 0;
    {
      ahdb::Stmt st("SELECT COUNT(*) FROM candidate WHERE project_id=?");
      st.bind(1, id);
      if (st.step()) candidate_count = st.integer(0);
    }
    data.set("member_count", Json(member_count));
    data.set("candidate_count", Json(candidate_count));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// ================================================================== 项目成员
void handle_members_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string project_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "项目不存在或无权访问",
                                    {"确认项目 ID", "非成员一律 404（避免项目探测）"}));
      return;
    }

    const bool include_removed =
        ahbiz::query_param(req, "include_removed", "") == "1";

    Json items = Json::array();
    {
      std::string sql =
          "SELECT m.user_id, m.role, m.created_at, m.created_by, m.deleted_at, m.deleted_by, "
          "COALESCE(u.name,''), COALESCE(u.username,''), COALESCE(u.role,'') "
          "FROM project_member m LEFT JOIN app_user u ON u.id = m.user_id "
          "WHERE m.project_id = ?";
      if (!include_removed) sql += " AND m.deleted_at = ''";
      sql += " ORDER BY m.created_at ASC, m.user_id ASC";
      ahdb::Stmt st(sql);
      st.bind(1, project_id);
      while (st.step()) {
        Json item = Json::object();
        item.set("user_id", Json(st.text(0)));
        item.set("role", Json(st.text(1)));
        item.set("created_at", Json(st.text(2)));
        item.set("created_by", Json(st.text(3)));
        item.set("deleted_at", Json(st.text(4)));
        item.set("deleted_by", Json(st.text(5)));
        item.set("name", Json(st.text(6)));
        item.set("username", Json(st.text(7)));
        item.set("user_role", Json(st.text(8)));
        items.push_back(item);
      }
    }
    Json data = Json::object();
    data.set("project", Json(project_id));
    data.set("items", items);
    data.set("total", Json(static_cast<int64_t>(items.size())));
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
  if (!can_manage_projects(ctx)) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001", "仅 admin/qs 可授权项目成员",
                                  {"用 admin 或 qs 令牌调用 POST /api/v1/projects/{id}/members"}));
    return;
  }
  const std::string project_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }

  const Json& in = body;
  const std::string user_id = ahbiz::trim_copy(
      in["user_id"].string_or(in["uid"].string_or(in["user"].string_or(""))));
  std::string role = ahbiz::trim_copy(in["role"].string_or("member"));
  if (role.empty()) role = "member";
  role = ahbiz::to_lower_ascii(role);

  std::vector<std::string> fixes;
  if (user_id.empty()) fixes.push_back("user_id 不能为空（目标账号的 uid，如 U-xxxxxx）");
  if (user_id.size() > 64) fixes.push_back("user_id 过长");
  if (!member_role_valid(role)) {
    fixes.push_back("role 只能是 owner / member / observer");
  }
  if (!fixes.empty()) {
    ahbiz::respond_error(res, ahbiz::make_error(422, "ACC-422-001", "成员参数不合法", fixes));
    return;
  }

  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!project_exists(project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "项目不存在",
                                                  {"确认项目 ID；先 POST /api/v1/projects"}));
      return;
    }
    {
      ahdb::Stmt st("SELECT 1 FROM app_user WHERE id = ? LIMIT 1");
      st.bind(1, user_id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "用户不存在：" + user_id,
                                                    {"user_id 用登录返回的 uid",
                                                     "账号必须先注册（邀请制）"}));
        return;
      }
    }

    std::string existing_id;
    std::string existing_deleted_at;
    {
      ahdb::Stmt st("SELECT id, deleted_at FROM project_member "
                    "WHERE project_id = ? AND user_id = ? LIMIT 1");
      st.bind(1, project_id).bind(2, user_id);
      if (st.step()) {
        existing_id = st.text(0);
        existing_deleted_at = st.text(1);
      }
    }
    if (!existing_id.empty() && existing_deleted_at.empty()) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    409, "ACC-409-001", "该用户已是项目成员",
                                    {"GET /api/v1/projects/" + project_id +
                                     "/members 查看现有角色",
                                     "改角色用同一接口前先 DELETE 再 POST"}));
      return;
    }

    bool revived = false;
    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      if (!existing_id.empty()) {
        // 软删除行复活：UNIQUE(project_id,user_id) 限制下不能重新 INSERT。
        ahdb::Stmt up(
            "UPDATE project_member SET role=?, deleted_at='', deleted_by='', "
            "created_at=?, created_by=? WHERE id=? AND deleted_at <> ''");
        up.bind(1, role).bind(2, now).bind(3, ctx.user_id).bind(4, existing_id);
        while (up.step()) {
        }
        revived = true;
      } else {
        ahdb::Stmt ins(
            "INSERT INTO project_member(id, project_id, user_id, role, created_at, created_by) "
            "VALUES(?,?,?,?,?,?)");
        ins.bind(1, new_member_id()).bind(2, project_id).bind(3, user_id).bind(4, role);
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

    Json payload = Json::object();
    payload.set("project", Json(project_id));
    payload.set("user_id", Json(user_id));
    payload.set("role", Json(role));
    payload.set("revived", Json(revived));
    if (!append_audit_event(ctx, "member.added", project_id + "/" + user_id, payload, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("project", Json(project_id));
    data.set("user_id", Json(user_id));
    data.set("role", Json(role));
    data.set("created_at", Json(now));
    data.set("created_by", Json(ctx.user_id));
    data.set("revived", Json(revived));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    if (looks_like_unique_violation(e)) {
      ahbiz::respond_error(res, ahbiz::make_error(409, "ACC-409-001", "该用户已是项目成员",
                                                  {"GET /api/v1/projects/" + project_id +
                                                   "/members 查看现有角色"}));
      return;
    }
    ahbiz::respond_error(res, internal_error(e));
  }
}

// 软删除成员（D2-08 语义）：只置 deleted_at/deleted_by，不物理删除。
void handle_members_remove(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  if (!can_manage_projects(ctx)) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001", "仅 admin/qs 可移除项目成员",
                                  {"用 admin 或 qs 令牌调用 "
                                   "DELETE /api/v1/projects/{id}/members/{user_id}"}));
    return;
  }
  const std::string project_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  const std::string user_id = req.matches.size() > 2 ? req.matches[2].str() : "";
  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!project_exists(project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "项目不存在",
                                                  {"确认项目 ID"}));
      return;
    }

    std::string role;
    {
      ahdb::Stmt st("SELECT role FROM project_member WHERE project_id=? AND user_id=? "
                    "AND deleted_at='' LIMIT 1");
      st.bind(1, project_id).bind(2, user_id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      404, "ACC-404-001", "该用户不是项目成员（或已移除）",
                                      {"GET /api/v1/projects/" + project_id +
                                       "/members 查看成员"}));
        return;
      }
      role = st.text(0);
    }
    if (role == "owner") {
      int64_t owners = 0;
      ahdb::Stmt st("SELECT COUNT(*) FROM project_member WHERE project_id=? AND role='owner' "
                    "AND deleted_at=''");
      st.bind(1, project_id);
      if (st.step()) owners = st.integer(0);
      if (owners <= 1) {
        ahbiz::respond_error(res, ahbiz::make_error(
                                      409, "ACC-409-001", "不能移除项目最后一个 owner",
                                      {"先把另一个成员设为 owner",
                                       "或由 admin 直接接管（admin 不受成员表限制）"}));
        return;
      }
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      ahdb::Stmt up("UPDATE project_member SET deleted_at=?, deleted_by=? "
                    "WHERE project_id=? AND user_id=? AND deleted_at=''");
      up.bind(1, now).bind(2, ctx.user_id).bind(3, project_id).bind(4, user_id);
      while (up.step()) {
      }
      // 同事务内撤销该用户全部令牌：被移除成员不得再用旧令牌访问（WB-02）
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

    Json payload = Json::object();
    payload.set("project", Json(project_id));
    payload.set("user_id", Json(user_id));
    payload.set("role", Json(role));
    payload.set("deleted_at", Json(now));
    if (!append_audit_event(ctx, "member.removed", project_id + "/" + user_id, payload,
                            error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("project", Json(project_id));
    data.set("user_id", Json(user_id));
    data.set("role", Json(role));
    data.set("removed", Json(true));
    data.set("deleted_at", Json(now));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// ================================================================== 候选版本
void handle_candidates_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const Json query =
      ahbiz::query_to_json(req, {"project", "project_id", "status", "cursor", "limit"});
  std::string project_id = ahbiz::trim_copy(query["project"].as_string());
  if (project_id.empty()) project_id = ahbiz::trim_copy(query["project_id"].as_string());
  // 兼容契约「单一真源」的 GET /projects/{id}/candidates 写法（项目 ID 在路径里）
  if (project_id.empty() && req.matches.size() > 1) {
    project_id = req.matches[1].str();
  }
  if (project_id.empty()) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  422, "ACC-422-001", "缺少 project 参数",
                                  {"用 GET /api/v1/candidates?project=ENG 指定项目"}));
    return;
  }
  const std::string status = ahbiz::trim_copy(query["status"].as_string());
  if (!status.empty() && status != "draft" && status != "frozen" &&
      status != "superseded") {
    ahbiz::respond_error(res, ahbiz::make_error(422, "ACC-422-001", "status 非法",
                                                {"status 只能是 draft/frozen/superseded",
                                                 "省略 status 返回全部"}));
    return;
  }

  std::string at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const int64_t limit = limit_of(query);

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "项目不存在或无权访问",
                                    {"确认项目 ID", "非成员一律 404（避免项目探测）"}));
      return;
    }

    std::string sql =
        "SELECT id, project_id, version, sha256, COALESCE(built_at,''), env_json, status, "
        "COALESCE(frozen_at,'') FROM candidate WHERE project_id = ?";
    if (!status.empty()) sql += " AND status = ?";
    if (!at.empty()) sql += " AND (COALESCE(built_at,'') < ? OR (COALESCE(built_at,'') = ? AND id < ?))";
    sql += " ORDER BY COALESCE(built_at,'') DESC, id DESC LIMIT ?";

    ahdb::Stmt st(sql);
    int idx = 1;
    st.bind(idx++, project_id);
    if (!status.empty()) st.bind(idx++, status);
    if (!at.empty()) {
      st.bind(idx++, at);
      st.bind(idx++, at);
      st.bind(idx++, last_id);
    }
    st.bind(idx++, limit + 1);

    Json items = Json::array();
    while (st.step()) items.push_back(candidate_from_stmt(st));

    std::string next;
    const bool has_more = static_cast<int64_t>(items.size()) > limit;
    if (has_more) {
      Json trimmed = Json::array();
      for (int64_t i = 0; i < limit; ++i) trimmed.push_back(items.at(static_cast<size_t>(i)));
      const Json& last = trimmed.at(trimmed.size() - 1);
      next = cursor_encode(last["built_at"].as_string(), last["id"].as_string());
      items = trimmed;
    }

    int64_t total = 0;  // 全量条数（不是本页条数）
    {
      std::string count_sql = "SELECT COUNT(*) FROM candidate WHERE project_id = ?";
      if (!status.empty()) count_sql += " AND status = ?";
      ahdb::Stmt cnt(count_sql);
      cnt.bind(1, project_id);
      if (!status.empty()) cnt.bind(2, status);
      if (cnt.step()) total = cnt.integer(0);
    }

    Json data = Json::object();
    data.set("project", Json(project_id));
    data.set("items", items);
    data.set("next_cursor", Json(next));
    data.set("total", Json(total));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_candidates_create(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  if (ctx.role == "client") {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001", "client（甲方只读）不能登记候选",
                                  {"用 dev/wb/bb/qs/admin 令牌调用",
                                   "甲方只能 GET 列表与详情"}));
    return;
  }
  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }

  const Json& in = body;
  const std::string id = ahbiz::trim_copy(in["id"].string_or(""));
  const std::string project_id = ahbiz::trim_copy(
      in["project"].string_or(in["project_id"].string_or("")));
  const std::string version = ahbiz::trim_copy(in["version"].string_or(""));
  const std::string sha = ahbiz::to_lower_ascii(
      ahbiz::trim_copy(in["sha256"].string_or(in["sha"].string_or(""))));
  std::string built_at = ahbiz::trim_copy(in["built_at"].string_or(""));
  if (built_at.empty()) built_at = ah::now_iso8601();

  std::vector<std::string> fixes;
  if (id.empty()) {
    fixes.push_back("id 不能为空（如 C-ENG-200）");
  } else if (!candidate_id_valid(id)) {
    fixes.push_back("id 只能包含字母/数字/._-，且以字母或数字开头（最长 64）");
  }
  if (project_id.empty()) fixes.push_back("project 不能为空（项目 ID，如 ENG）");
  if (version.empty()) fixes.push_back("version 不能为空（如 0.1.0 或 2026.12.10）");
  if (version.size() > 64) fixes.push_back("version 最多 64 个字符");
  if (sha.empty()) {
    fixes.push_back("sha256 不能为空（构建产物的 64 位十六进制 SHA256）");
  } else if (!ahbiz::is_hex64(sha)) {
    fixes.push_back("sha256 必须是 64 位十六进制（当前长度 " + std::to_string(sha.size()) +
                    "）");
  }
  if (!fixes.empty()) {
    const bool only_sha = sha.empty() || !ahbiz::is_hex64(sha);
    ahbiz::respond_error(res, ahbiz::make_error(
                                  422, only_sha && fixes.size() == 1 ? "ACC-422-002"
                                                                    : "ACC-422-001",
                                  "候选参数不合法", fixes));
    return;
  }

  try {
    const std::string now = ah::now_iso8601();
    const std::string env_json = env_json_text(in);
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "项目不存在或无权访问",
                                    {"确认项目 ID",
                                     "让 admin/qs 用 POST /api/v1/projects/" + project_id +
                                         "/members 授权后再提交候选"}));
      return;
    }
    {
      ahdb::Stmt st("SELECT 1 FROM candidate WHERE id = ? LIMIT 1");
      st.bind(1, id);
      if (st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(409, "ACC-409-001",
                                                    "候选 ID 已存在：" + id,
                                                    {"换一个候选 ID",
                                                     "GET /api/v1/candidates?project=" +
                                                         project_id + " 查看已有候选"}));
        return;
      }
    }
    {
      ahdb::Stmt st("SELECT id FROM candidate WHERE project_id = ? AND version = ? LIMIT 1");
      st.bind(1, project_id).bind(2, version);
      if (st.step()) {
        ahbiz::respond_error(
            res, ahbiz::make_error(409, "ACC-409-001",
                                   "同项目同版本已登记候选：" + st.text(0) + "（version=" +
                                       version + "）",
                                   {"同 project+version 只能有一个候选",
                                    "换 version，或冻结旧候选后再登记新版本"}));
        return;
      }
    }
    {
      ahdb::Stmt st("SELECT id, project_id FROM candidate WHERE sha256 = ? LIMIT 1");
      st.bind(1, sha);
      if (st.step()) {
        ahbiz::respond_error(
            res, ahbiz::make_error(409, "ACC-409-002",
                                   "该 sha256 已登记为候选 " + st.text(0) + "（项目 " +
                                       st.text(1) + "）",
                                   {"candidate.sha256 在 001 中是全局 UNIQUE",
                                    "同一构建产物只登记一次；跨项目复用需先确认一致性"}));
        return;
      }
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      ahdb::Stmt ins(
          "INSERT INTO candidate(id, project_id, version, sha256, built_at, env_json, status, "
          "frozen_at, version_no) VALUES(?,?,?,?,?,?,'draft','',1)");
      ins.bind(1, id).bind(2, project_id).bind(3, version).bind(4, sha).bind(5, built_at);
      ins.bind(6, env_json);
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

    Json payload = Json::object();
    payload.set("id", Json(id));
    payload.set("project", Json(project_id));
    payload.set("version", Json(version));
    payload.set("sha256", Json(sha));
    payload.set("built_at", Json(built_at));
    if (!append_audit_event(ctx, "candidate.created", id, payload, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("id", Json(id));
    data.set("project", Json(project_id));
    data.set("project_id", Json(project_id));
    data.set("version", Json(version));
    data.set("sha256", Json(sha));
    data.set("built_at", Json(built_at));
    data.set("created_at", Json(built_at));
    data.set("env", parse_env_json(env_json));
    data.set("status", Json("draft"));
    data.set("frozen_at", Json(""));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    if (looks_like_unique_violation(e)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    409, "ACC-409-001", "候选 ID / 版本 / sha256 与已有候选冲突",
                                    {"换 id 或 version",
                                     "同 sha256 全局只允许登记一次"}));
      return;
    }
    ahbiz::respond_error(res, internal_error(e));
  }
}

void handle_candidates_get(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string project_id;
    {
      ahdb::Stmt st("SELECT project_id FROM candidate WHERE id = ? LIMIT 1");
      st.bind(1, id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "候选不存在",
                                                    {"确认候选 ID"}));
        return;
      }
      project_id = st.text(0);
    }
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "候选不存在或无权访问",
                                    {"非成员一律 404（避免项目探测）"}));
      return;
    }
    Json data;
    {
      ahdb::Stmt st(
          "SELECT id, project_id, version, sha256, COALESCE(built_at,''), env_json, status, "
          "COALESCE(frozen_at,'') FROM candidate WHERE id = ?");
      st.bind(1, id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "候选不存在",
                                                    {"确认候选 ID"}));
        return;
      }
      data = candidate_from_stmt(st);
    }
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// draft → frozen；已 frozen → 409（状态机只允许声明内的转移）。
void handle_candidates_freeze(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  if (ctx.role == "client") {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001", "client（甲方只读）不能冻结候选",
                                  {"用 dev/wb/bb/qs/admin 令牌调用"}));
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    const std::string now = ah::now_iso8601();
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());

    std::string project_id;
    std::string version;
    std::string sha;
    std::string status;
    {
      ahdb::Stmt st("SELECT project_id, version, sha256, status FROM candidate WHERE id = ?");
      st.bind(1, id);
      if (!st.step()) {
        ahbiz::respond_error(res, ahbiz::make_error(404, "ACC-404-001", "候选不存在",
                                                    {"确认候选 ID"}));
        return;
      }
      project_id = st.text(0);
      version = st.text(1);
      sha = st.text(2);
      status = st.text(3);
    }
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, ahbiz::make_error(
                                    404, "ACC-404-001", "候选不存在或无权访问",
                                    {"非成员一律 404（避免项目探测）"}));
      return;
    }
    if (status != "draft") {
      ahbiz::respond_error(
          res, ahbiz::make_error(409, "ACC-409-001",
                                 "候选当前状态为 " + status + "，只有 draft 可冻结",
                                 {"已 frozen：GET /api/v1/candidates/" + id + " 查看 frozen_at",
                                  "superseded 版本不可再冻结"}));
      return;
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      ahdb::Stmt up("UPDATE candidate SET status='frozen', frozen_at=?, "
                    "version_no=version_no+1 WHERE id=? AND status='draft'");
      up.bind(1, now).bind(2, id);
      while (up.step()) {
      }
      if (sqlite3_changes(db_handle()) != 1) {
        try {
          exec_or_throw("ROLLBACK");
        } catch (...) {
        }
        ahbiz::respond_error(res, ahbiz::make_error(
                                      409, "ACC-409-001", "候选状态已被并发改变，冻结失败",
                                      {"重新 GET 候选详情确认 status 后重试"}));
        return;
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

    Json payload = Json::object();
    payload.set("id", Json(id));
    payload.set("project", Json(project_id));
    payload.set("version", Json(version));
    payload.set("sha256", Json(sha));
    payload.set("from_status", Json("draft"));
    payload.set("to_status", Json("frozen"));
    payload.set("frozen_at", Json(now));
    if (!append_audit_event(ctx, "candidate.frozen", id, payload, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("id", Json(id));
    data.set("project", Json(project_id));
    data.set("project_id", Json(project_id));
    data.set("version", Json(version));
    data.set("sha256", Json(sha));
    data.set("status", Json("frozen"));
    data.set("frozen_at", Json(now));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

}  // namespace

void mount_projects(httplib::Server& svr) {
  // 项目
  svr.Get("/api/v1/projects", handle_projects_list);
  svr.Post("/api/v1/projects", handle_projects_create);
  svr.Get(R"(/api/v1/projects/([A-Za-z0-9._-]+))", handle_projects_get);

  // 项目成员（D2-02）：授权 / 列表 / 软删除
  svr.Get(R"(/api/v1/projects/([A-Za-z0-9._-]+)/members)", handle_members_list);
  svr.Post(R"(/api/v1/projects/([A-Za-z0-9._-]+)/members)", handle_members_add);
  // DELETE 是契约要求的语义；POST .../remove 是同义别名（前端 CORS 只放行 GET/POST 时可用）
  svr.Delete(R"(/api/v1/projects/([A-Za-z0-9._-]+)/members/([A-Za-z0-9._-]+))",
             handle_members_remove);
  svr.Post(R"(/api/v1/projects/([A-Za-z0-9._-]+)/members/([A-Za-z0-9._-]+)/remove)",
           handle_members_remove);

  // 候选
  svr.Get("/api/v1/candidates", handle_candidates_list);
  svr.Post("/api/v1/candidates", handle_candidates_create);
  svr.Get(R"(/api/v1/candidates/([A-Za-z0-9._-]+))", handle_candidates_get);
  svr.Post(R"(/api/v1/candidates/([A-Za-z0-9._-]+)/freeze)", handle_candidates_freeze);
  // 契约「单一真源」的项目内写法，等价于 GET /api/v1/candidates?project={id}
  svr.Get(R"(/api/v1/projects/([A-Za-z0-9._-]+)/candidates)", handle_candidates_list);
}
