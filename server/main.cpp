#include <mutex>
#include <unordered_map>
#include <deque>
// main.cpp — AcceptanceHub D1 服务骨架
// 依赖：cpp-httplib（third_party/httplib.h）、SQLite amalgamation、自研 SHA256
// 范围：health + 鉴权（register/login/me/logout）+ 启动迁移 + 全请求审计
#include "auth.h"
#include "db.h"
#include "util.h"

#include "api_evidence.h"
#include "api_intake.h"
#include "api_orders.h"
#include "api_projects.h"
#include "api_signature.h"
#include "api_profile.h"
#include "api_audit.h"
#include "api_tenant.h"
#include "api_quota.h"
#include "api_ops.h"
#include "api_review.h"

#include "httplib.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "1.0.0";

// 构建 ID：同一次发布必须把同一个值注入前后端（DEP-B42）。
// 由构建脚本 -DAH_BUILD_ID=... 传入；未传则为 dev-local（本地开发）。
#ifndef AH_BUILD_ID
#define AH_BUILD_ID "dev-local"
#endif
constexpr const char* kBuildId = AH_BUILD_ID;
constexpr int kDefaultPort = 18124;
constexpr const char* kDefaultHost = "127.0.0.1";
constexpr const char* kDefaultDb = "data/accepthub.db";

struct Options {
  std::string db_path = kDefaultDb;
  std::string host = kDefaultHost;
  int port = kDefaultPort;
};

httplib::Server* g_server = nullptr;
int64_t g_started_ms = 0;
thread_local bool t_audited = false;

const std::vector<std::string>& known_roles() {
  static const std::vector<std::string> roles = {"admin", "qs", "dev", "wb", "bb", "client"};
  return roles;
}

bool is_known_role(const std::string& role) {
  for (const auto& r : known_roles()) {
    if (r == role) return true;
  }
  return false;
}

int64_t token_ttl_hours() {
  const char* env = std::getenv("AH_TOKEN_TTL_HOURS");
  if (!env || !*env) return 168;  // 默认 7 天
  char* end = nullptr;
  long long value = std::strtoll(env, &end, 10);
  if (end == env || *end != '\0') return 168;
  if (value <= 0) return 0;  // 0/负数 = 不设过期（仅限内网调试）
  if (value > 24 * 365) return 24 * 365;
  return value;
}

// ------------------------------------------------------------------ 响应
void send_json(httplib::Response& res, int status, const ah::Json& body) {
  res.status = status;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

void send_ok(httplib::Response& res, const ah::Json& data, int status = 200) {
  ah::Json body = ah::Json::make_object();
  body.set("ok", ah::Json::boolean(true));
  body.set("data", data);
  send_json(res, status, body);
}

void send_error(httplib::Response& res, int status, const std::string& error,
                const std::string& code, const std::vector<std::string>& fixes) {
  ah::Json body = ah::Json::make_object();
  body.set("ok", ah::Json::boolean(false));
  body.set("error", ah::Json::text(error));
  body.set("code", ah::Json::text(code));
  ah::Json arr = ah::Json::make_array();
  for (const auto& fix : fixes) arr.push(ah::Json::text(fix));
  body.set("fixes", arr);
  send_json(res, status, body);
}

// ------------------------------------------------------------------ 审计（所有请求）
// 探活类请求不写审计：容器健康检查/监控每 10~30 秒一次，会瞬间把审计链刷成
// "GET /api/v1/health"（BB5-F03 实测 20 分钟 64→96 条，且 seq=1..3 全是 health）。
// 审计要留的是"谁做了什么业务动作"，不是"谁在探活"。
static bool is_probe_path(const std::string& path) {
  return path == "/api/v1/health" || path == "/api/v1/ops/health";
}

void audit_request(const httplib::Request& req, httplib::Response& res,
                   const AuthContext* ctx) {
  ah::Json detail = ah::Json::make_object();
  detail.set("method", ah::Json::text(req.method));
  detail.set("path", ah::Json::text(req.path));
  detail.set("status", ah::Json::number(res.status));
  detail.set("ip", ah::Json::text(req.remote_addr));
  if (ctx && ctx->ok && !ctx->token_id.empty()) {
    detail.set("token_id", ah::Json::text(ctx->token_id));
  }
  // 只有"限流 429"跳过审计（WB2-06）：高频被限流会把审计刷爆。
  // 配额 429（ACC-429-001）是业务事实，必须留痕（BB3-E2）。
  if (res.status == 429 && res.body.find("ACC-429-002") != std::string::npos) {
    return;
  }
  const std::string actor = (ctx && ctx->ok) ? ctx->user_id : "anonymous";
  const std::string role = (ctx && ctx->ok) ? ctx->role : "anon";
  std::string err;
  if (is_probe_path(req.path)) {
    return;
  }
  ahdb::append_audit(actor, role, "api.request", req.path, detail.dump(), err);
}


// ------------------------------------------------------------------ 限流（R17-C05）
// 按 令牌（已登录）或 IP（未登录）做滑动窗口计数；超限 429 + Retry-After。
// 目的不是精确计费，而是让「刷接口把单机打挂」不成立。
namespace {

struct RateWindow {
  std::deque<std::chrono::steady_clock::time_point> hits;
};

std::mutex& rate_mutex() {
  static std::mutex m;
  return m;
}

std::unordered_map<std::string, RateWindow>& rate_table() {
  static std::unordered_map<std::string, RateWindow> t;
  return t;
}

long long rate_limit_per_min() {
  static long long v = [] {
    const char* env = std::getenv("AH_RATE_LIMIT");
    if (!env || !*env) return 300LL;
    try {
      return std::stoll(env);
    } catch (...) {
      return 300LL;
    }
  }();
  return v;
}

// 返回 0 = 放行；>0 = 需要等待的秒数
int rate_limit_hit(const std::string& key, long long limit) {
  if (limit <= 0) return 0;
  using clock = std::chrono::steady_clock;
  const auto now = clock::now();
  const auto window = std::chrono::minutes(1);
  std::lock_guard<std::mutex> lock(rate_mutex());
  auto& w = rate_table()[key];
  while (!w.hits.empty() && now - w.hits.front() > window) w.hits.pop_front();
  if (static_cast<long long>(w.hits.size()) >= limit) {
    const auto remain = std::chrono::duration_cast<std::chrono::seconds>(
        window - (now - w.hits.front()));
    return remain.count() > 0 ? static_cast<int>(remain.count()) : 1;
  }
  w.hits.push_back(now);
  // 简单的表膨胀控制：超过 5000 个 key 清理空窗口
  if (rate_table().size() > 5000) {
    for (auto it = rate_table().begin(); it != rate_table().end();) {
      if (it->second.hits.empty()) it = rate_table().erase(it);
      else ++it;
    }
  }
  return 0;
}

}  // namespace

void finish(const httplib::Request& req, httplib::Response& res, const AuthContext* ctx) {
  if (t_audited) return;
  t_audited = true;
  // WB-06：多数处理器传 nullptr，导致业务请求审计全记为 anonymous、没有 token_id。
  // 这里兜底解析一次令牌，让审计能归因到具体账号与令牌。
  if (ctx) {
    audit_request(req, res, ctx);
    return;
  }
  AuthContext parsed = auth::authenticate(req);
  audit_request(req, res, parsed.ok ? &parsed : nullptr);
}

// ------------------------------------------------------------------ 鉴权错误
int status_for_auth_error(const AuthContext& ctx) {
  if (!ctx.ok && ctx.code.rfind("ACC-5", 0) == 0) return 500;
  if (!ctx.ok && ctx.code == "ACC-403-001") return 403;
  return 401;
}

void send_auth_error(httplib::Response& res, const AuthContext& ctx) {
  send_error(res, status_for_auth_error(ctx), ctx.error, ctx.code,
             {"登录后在请求头加 Authorization: Bearer <token>",
              "确认令牌未撤销、未过期", "重新调用 POST /api/v1/auth/login"});
}

// ------------------------------------------------------------------ 请求体
bool read_json_object(const httplib::Request& req, httplib::Response& res, ah::Json& out) {
  const std::string ctype = ah::to_lower(req.get_header_value("Content-Type"));
  if (ctype.compare(0, 16, "application/json") != 0) {
    send_error(res, 415, "只接受 application/json（不接受 form-urlencoded）", "ACC-415-001",
               {"设置请求头 Content-Type: application/json", "请求体提交 JSON 对象"});
    return false;
  }
  if (req.body.empty()) {
    send_error(res, 422, "请求体为空", "ACC-422-001", {"提交 JSON 对象"});
    return false;
  }
  if (!ah::is_valid_utf8(req.body)) {
    send_error(res, 400, "请求体不是合法的 UTF-8", "ACC-400-002",
               {"以 UTF-8 无 BOM 编码提交 JSON", "不要用 GBK/ANSI 编码"});
    return false;
  }
  std::string err;
  if (!ah::parse_json(req.body, out, err)) {
    send_error(res, 400, "JSON 解析失败：" + err, "ACC-400-001",
               {"检查 JSON 语法（引号、逗号、括号）", "请求体必须是 UTF-8 编码"});
    return false;
  }
  if (!out.is_object()) {
    send_error(res, 400, "请求体必须是 JSON 对象", "ACC-400-001", {"改为 {\"key\":\"value\"} 形式"});
    return false;
  }
  return true;
}

// ------------------------------------------------------------------ 邀请码
struct InviteResult {
  bool ok = false;
  std::string role;
  bool from_table = false;
  std::string message;
  std::string code;
};

// 调用方须持有 ahdb::mutex()
InviteResult check_invite(const std::string& invite) {
  InviteResult result;
  const std::string code = ah::trim(invite);

  ahdb::Stmt stmt("SELECT role_scope, expires_at, used_by FROM invite_code WHERE code = ? LIMIT 1");
  stmt.bind(1, code);
  if (stmt.step()) {
    const std::string role = stmt.text(0);
    const std::string expires_at = stmt.text(1);
    const std::string used_by = stmt.text(2);
    if (!used_by.empty()) {
      result.message = "邀请码已被使用";
      result.code = "ACC-403-002";
      return result;
    }
    if (!expires_at.empty() && expires_at <= ah::now_iso8601()) {
      result.message = "邀请码已过期";
      result.code = "ACC-403-002";
      return result;
    }
    result.ok = true;
    result.role = is_known_role(role) ? role : "dev";
    result.from_table = true;
    return result;
  }

  const char* env = std::getenv("AH_INVITE");
  // 环境变量邀请码是永久的、不限次数（红队 A1）：生产环境必须显式开启，
  // 否则一旦部署时带了 AH_INVITE，任何人都能以任意角色注册。
  const char* allow_env_invite = std::getenv("AH_ALLOW_ENV_INVITE");
  const bool env_invite_allowed = (allow_env_invite && std::string(allow_env_invite) == "1");
  if (env && *env && !env_invite_allowed) {
    static bool warned = false;
    if (!warned) {
      warned = true;
      std::fprintf(stderr,
                   "[warn] 检测到 AH_INVITE，但未设置 AH_ALLOW_ENV_INVITE=1："
                   "环境变量邀请码已禁用（它永久有效且不限次数）。\n"
                   "       生产请使用一次性邀请码（invite_code 表）；仅开发机可设 "
                   "AH_ALLOW_ENV_INVITE=1。\n");
    }
  }
  if (env && *env && env_invite_allowed && ah::const_time_eq(code, std::string(env))) {
    const char* env_role = std::getenv("AH_INVITE_ROLE");
    std::string role = (env_role && *env_role) ? env_role : "dev";
    result.ok = true;
    result.role = is_known_role(role) ? role : "dev";
    result.from_table = false;
    return result;
  }

  result.message = "邀请码无效";
  result.code = "ACC-403-002";
  return result;
}

// ------------------------------------------------------------------ 字段校验
bool valid_account(const std::string& account) {
  if (account.size() < 2 || account.size() > 64) return false;
  for (unsigned char c : account) {
    if (c < 0x20) return false;
  }
  return true;
}

std::string join_fields(const std::vector<std::string>& fields) {
  std::string out;
  for (size_t i = 0; i < fields.size(); ++i) {
    if (i) out += "、";
    out += fields[i];
  }
  return out;
}

ah::Json string_array(const std::vector<std::string>& values) {
  ah::Json arr = ah::Json::make_array();
  for (const auto& v : values) arr.push(ah::Json::text(v));
  return arr;
}

// ------------------------------------------------------------------ handlers
void handle_health(const httplib::Request& req, httplib::Response& res) {
  const bool db_ok = ahdb::alive();
  if (!db_ok) {
    send_error(res, 503, "数据库不可用", "ACC-503-001",
               {"检查数据库文件权限与磁盘空间", "查看服务端日志"});
    finish(req, res, nullptr);
    return;
  }
  ah::Json data = ah::Json::make_object();
  data.set("version", ah::Json::text(kVersion));
  data.set("build_id", ah::Json::text(kBuildId));
  data.set("db", ah::Json::text("ok"));
  data.set("uptime_s", ah::Json::number(static_cast<double>((ah::mono_ms() - g_started_ms) / 1000)));
  send_ok(res, data);
  finish(req, res, nullptr);
}

void handle_register(const httplib::Request& req, httplib::Response& res) {
  ah::Json body;
  if (!read_json_object(req, res, body)) {
    finish(req, res, nullptr);
    return;
  }

  std::string account = ah::trim(body.get_string("username"));
  if (account.empty()) account = ah::trim(body.get_string("name"));
  std::string display = ah::trim(body.get_string("name"));
  if (display.empty()) display = account;
  std::string password = body.get_string("pass");
  if (password.empty()) password = body.get_string("password");
  std::string invite = ah::trim(body.get_string("invite"));
  if (invite.empty()) invite = ah::trim(body.get_string("invite_code"));

  std::vector<std::string> missing;
  if (account.empty()) missing.push_back("username/name");
  if (password.empty()) missing.push_back("pass/password");
  if (invite.empty()) missing.push_back("invite");
  if (!missing.empty()) {
    send_error(res, 422, "缺少必填字段：" + join_fields(missing), "ACC-422-001",
               {"POST /api/v1/auth/register 需要 " + join_fields(missing),
                "邀请码向管理员索取（或配置 AH_INVITE）"});
    finish(req, res, nullptr);
    return;
  }
  if (!valid_account(account)) {
    send_error(res, 422, "账号长度需为 2-64 个字符且不含控制字符", "ACC-422-001",
               {"账号 2-64 个字符", "避免前后空格"});
    finish(req, res, nullptr);
    return;
  }
  // 统一门槛：6-128（与 /auth/password 一致）。6 位是下限，建议 8 位以上。
  if (password.size() < 6 || password.size() > 128) {
    send_error(res, 422, "密码长度需为 6-128 个字符（建议 8 位以上）", "ACC-422-001",
               {"密码至少 8 位", "建议同时包含字母、数字、符号"});
    finish(req, res, nullptr);
    return;
  }
  if (display.size() > 64) {
    send_error(res, 422, "显示名过长（最多 64 字符）", "ACC-422-001", {"缩短显示名"});
    finish(req, res, nullptr);
    return;
  }

  try {
    // PBKDF2 100k 次放在锁外，避免阻塞其它请求
    const std::string password_hash = ah::hash_password(password);

    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());

    InviteResult invite_result = check_invite(invite);
    if (!invite_result.ok) {
      send_error(res, 403, invite_result.message, invite_result.code,
                 {"向管理员索取有效邀请码", "确认邀请码未过期、未使用",
                  "若使用环境变量，确认 AH_INVITE 与请求一致"});
      finish(req, res, nullptr);
      return;
    }

    {
      ahdb::Stmt dup("SELECT 1 FROM app_user WHERE lower(username) = lower(?) LIMIT 1");
      dup.bind(1, account);
      if (dup.step()) {
        send_error(res, 409, "账号已存在", "ACC-409-001", {"换一个账号名", "直接调用登录接口"});
        finish(req, res, nullptr);
        return;
      }
    }

    std::string uid;
    for (int attempt = 0; attempt < 5 && uid.empty(); ++attempt) {
      std::string candidate = "U-" + ah::random_hex(6);
      ahdb::Stmt q("SELECT 1 FROM app_user WHERE id = ? LIMIT 1");
      q.bind(1, candidate);
      if (!q.step()) uid = candidate;
    }
    if (uid.empty()) {
      send_error(res, 500, "无法生成用户 ID", "ACC-500-001", {"稍后重试"});
      finish(req, res, nullptr);
      return;
    }

    exec_or_throw("BEGIN IMMEDIATE");
    bool committed = false;
    try {
      ahdb::Stmt ins(
          "INSERT INTO app_user(id, username, name, role, password_hash, password_algo, "
          "must_change, status, created_by) "
          "VALUES(?, ?, ?, ?, ?, 'pbkdf2-sha256', 0, 'active', 'invite')");
      ins.bind(1, uid)
          .bind(2, account)
          .bind(3, display)
          .bind(4, invite_result.role)
          .bind(5, password_hash);
      while (ins.step()) {
      }

      if (invite_result.from_table) {
        ahdb::Stmt upd(
            "UPDATE invite_code SET used_by = ?, used_at = ? WHERE code = ? AND used_by IS NULL");
        upd.bind(1, uid).bind(2, ah::now_iso8601()).bind(3, invite);
        while (upd.step()) {
        }
        if (sqlite3_changes(db_handle()) != 1) {
          throw std::runtime_error("邀请码已被使用");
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

    ah::Json detail = ah::Json::make_object();
    detail.set("account", ah::Json::text(account));
    detail.set("role", ah::Json::text(invite_result.role));
    detail.set("invite_source", ah::Json::text(invite_result.from_table ? "invite_code" : "env"));
    std::string audit_err;
    ahdb::append_audit(uid, invite_result.role, "auth.register", uid, detail.dump(), audit_err);

    ah::Json data = ah::Json::make_object();
    data.set("uid", ah::Json::text(uid));
    data.set("name", ah::Json::text(display));
    data.set("role", ah::Json::text(invite_result.role));
    data.set("projects", ah::Json::make_array());
    send_ok(res, data);

    AuthContext registered;
    registered.ok = true;
    registered.user_id = uid;
    registered.name = display;
    registered.role = invite_result.role;
    finish(req, res, &registered);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("注册失败：") + e.what(), "ACC-500-001",
               {"查看服务端日志", "确认数据库可写"});
    finish(req, res, nullptr);
  }
}

void handle_login(const httplib::Request& req, httplib::Response& res) {
  ah::Json body;
  if (!read_json_object(req, res, body)) {
    finish(req, res, nullptr);
    return;
  }

  std::string account = ah::trim(body.get_string("name"));
  if (account.empty()) account = ah::trim(body.get_string("username"));
  std::string password = body.get_string("pass");
  if (password.empty()) password = body.get_string("password");

  if (account.empty() || password.empty()) {
    std::vector<std::string> fixes;
    if (account.empty()) fixes.push_back("name（或 username）不能为空");
    if (password.empty()) fixes.push_back("pass（或 password）不能为空");
    send_error(res, 422, "缺少必填字段", "ACC-422-001", fixes);
    finish(req, res, nullptr);
    return;
  }

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());

    struct UserRow {
      bool found = false;
      std::string id;
      std::string name;
      std::string role;
      std::string password_hash;
      std::string status;
      std::string locked_until;
      int64_t fail_count = 0;
    } row;

    {
      ahdb::Stmt q(
          "SELECT id, name, role, password_hash, status, fail_count, locked_until "
          "FROM app_user WHERE lower(username) = lower(?) LIMIT 1");
      q.bind(1, account);
      if (q.step()) {
        row.found = true;
        row.id = q.text(0);
        row.name = q.text(1);
        row.role = q.text(2);
        row.password_hash = q.text(3);
        row.status = q.text(4);
        row.fail_count = q.integer(5);
        row.locked_until = q.text(6);
      }
    }

    std::string user_agent = req.get_header_value("User-Agent");
    if (user_agent.size() > 256) user_agent.resize(256);

    auto log_login = [&](const std::string& result, const std::string& user_id) {
      ahdb::Stmt ev(
          "INSERT INTO login_event(username, user_id, result, client_ip, user_agent) "
          "VALUES(?, ?, ?, ?, ?)");
      ev.bind(1, account);
      if (user_id.empty()) {
        ev.bind_null(2);
      } else {
        ev.bind(2, user_id);
      }
      ev.bind(3, result).bind(4, req.remote_addr).bind(5, user_agent);
      while (ev.step()) {
      }
    };

    auto reply_failure = [&](const std::string& message, const std::string& code,
                             const std::vector<std::string>& fixes) {
      ah::Json detail = ah::Json::make_object();
      detail.set("account", ah::Json::text(account));
      std::string audit_err;
      ahdb::append_audit("anonymous", "anon", "auth.login.failed", account, detail.dump(),
                         audit_err);
      send_error(res, 200, message, code, fixes);
      finish(req, res, nullptr);
    };

    if (!row.found) {
      log_login("unknown_user", "");
      reply_failure("账号不存在", "ACC-401-002",
                    {"核对账号拼写", "联系管理员在服务端开户（DEP-B34）"});
      return;
    }
    if (row.status != "active") {
      log_login("disabled", row.id);
      reply_failure("账号已禁用", "ACC-403-001", {"联系管理员恢复账号"});
      return;
    }
    const std::string now = ah::now_iso8601();
    if (!row.locked_until.empty() && row.locked_until > now) {
      log_login("locked", row.id);
      reply_failure("账号已锁定，请稍后再试", "ACC-401-005",
                    {"等待锁定结束（15 分钟）", "联系管理员解锁"});
      return;
    }

    if (!ah::verify_password(password, row.password_hash)) {
      int64_t fails = row.fail_count + 1;
      std::string locked_until;
      if (fails >= 5) {
        fails = 0;
        locked_until = ah::iso8601_after(15 * 60);
      }
      ahdb::Stmt upd("UPDATE app_user SET fail_count = ?, locked_until = ? WHERE id = ?");
      upd.bind(1, fails).bind(2, locked_until).bind(3, row.id);
      while (upd.step()) {
      }
      log_login("bad_password", row.id);
      reply_failure("密码错误", "ACC-401-002",
                    {"重新输入密码（注意大小写）", "连续失败 5 次会锁定 15 分钟",
                     "忘记密码请联系管理员重置"});
      return;
    }

    {
      ahdb::Stmt upd("UPDATE app_user SET fail_count = 0, locked_until = '', last_login_at = ? WHERE id = ?");
      upd.bind(1, now).bind(2, row.id);
      while (upd.step()) {
      }
    }

    // 令牌：32 字节随机 → 64 hex；库里只存 sha256
    const std::string token = ah::random_hex(32);
    std::string token_id;
    for (int attempt = 0; attempt < 5 && token_id.empty(); ++attempt) {
      std::string candidate = "TK-" + ah::random_hex(6);
      ahdb::Stmt q("SELECT 1 FROM api_token WHERE id = ? LIMIT 1");
      q.bind(1, candidate);
      if (!q.step()) token_id = candidate;
    }
    if (token_id.empty()) {
      send_error(res, 500, "无法生成令牌 ID", "ACC-500-001", {"稍后重试"});
      finish(req, res, nullptr);
      return;
    }

    // 登录响应与令牌必须用同一份项目列表（BB-02）
    std::string projects_json = "[]";
    std::vector<std::string> login_projects;

    const int64_t ttl_hours = token_ttl_hours();
    const std::string expires_at =
        ttl_hours > 0 ? ah::iso8601_after(ttl_hours * 3600) : std::string();
    {
      // 登录即写入"当前有效成员项目"，否则新账号拿到空列表会被 deny-by-default 全拒（WB-01 修正后）
      {
        ahdb::Stmt q("SELECT project_id FROM project_member WHERE user_id=? "
                     "AND (deleted_at IS NULL OR deleted_at='') ORDER BY project_id");
        q.bind(1, row.id);
        std::vector<std::string> pids;
        while (q.step()) pids.push_back(q.text(0));
        if (!pids.empty()) {
          ah::Json arr = ah::Json::make_array();
          for (const auto& pid : pids) { arr.push(ah::Json::text(pid)); login_projects.push_back(pid); }
          projects_json = arr.dump();
        } else if (row.role == "admin") {
          ahdb::Stmt q2("SELECT id FROM project ORDER BY id");
          ah::Json arr2 = ah::Json::make_array();
          while (q2.step()) {
            const std::string pid = q2.text(0);
            arr2.push(ah::Json::text(pid));
            login_projects.push_back(pid);
          }
          projects_json = arr2.dump();
        }
      }
      ahdb::Stmt ins(
          "INSERT INTO api_token(id, user_id, project_ids_json, role, token_hash, expires_at, "
          "revoked_at) VALUES(?, ?, ?, ?, ?, ?, '')");
      ins.bind(1, token_id)
          .bind(2, row.id)
          .bind(3, projects_json)
          .bind(4, row.role)
          .bind(5, auth::token_hash(token))
          .bind(6, expires_at);
      while (ins.step()) {
      }
    }
    log_login("ok", row.id);

    ah::Json detail = ah::Json::make_object();
    detail.set("token_id", ah::Json::text(token_id));
    detail.set("account", ah::Json::text(account));
    detail.set("expires_at", ah::Json::text(expires_at));
    std::string audit_err;
    ahdb::append_audit(row.id, row.role, "auth.login", row.id, detail.dump(), audit_err);

    ah::Json data = ah::Json::make_object();
    data.set("token", ah::Json::text(token));
    data.set("uid", ah::Json::text(row.id));
    data.set("name", ah::Json::text(row.name));
    data.set("role", ah::Json::text(row.role));
    data.set("projects", string_array(login_projects));
    send_ok(res, data);

    AuthContext ctx;
    ctx.ok = true;
    ctx.user_id = row.id;
    ctx.name = row.name;
    ctx.role = row.role;
    ctx.token_id = token_id;
    finish(req, res, &ctx);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("登录失败：") + e.what(), "ACC-500-001",
               {"查看服务端日志", "确认数据库可读"});
    finish(req, res, nullptr);
  }
}

void handle_me(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    send_auth_error(res, ctx);
    finish(req, res, nullptr);
    return;
  }
  ah::Json data = ah::Json::make_object();
  data.set("uid", ah::Json::text(ctx.user_id));
  data.set("name", ah::Json::text(ctx.name));
  data.set("role", ah::Json::text(ctx.role));
  data.set("projects", string_array(ctx.projects));
  send_ok(res, data);
  finish(req, res, &ctx);
}

void handle_logout(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    send_auth_error(res, ctx);
    finish(req, res, nullptr);
    return;
  }
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    bool revoked = false;
    {
      ahdb::Stmt upd("UPDATE api_token SET revoked_at = ? WHERE id = ? AND revoked_at = ''");
      upd.bind(1, ah::now_iso8601()).bind(2, ctx.token_id);
      while (upd.step()) {
      }
      revoked = sqlite3_changes(db_handle()) > 0;
    }
    ah::Json detail = ah::Json::make_object();
    detail.set("token_id", ah::Json::text(ctx.token_id));
    std::string audit_err;
    ahdb::append_audit(ctx.user_id, ctx.role, "auth.logout", ctx.user_id, detail.dump(),
                       audit_err);

    ah::Json data = ah::Json::make_object();
    data.set("revoked", ah::Json::boolean(revoked));
    send_ok(res, data);
    finish(req, res, &ctx);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("注销失败：") + e.what(), "ACC-500-001",
               {"查看服务端日志"});
    finish(req, res, nullptr);
  }
}

void handle_password(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    send_auth_error(res, ctx);
    finish(req, res, nullptr);
    return;
  }

  ah::Json body;
  if (!read_json_object(req, res, body)) {
    finish(req, res, &ctx);
    return;
  }

  std::string old_password = body.get_string("old");
  if (old_password.empty()) old_password = body.get_string("old_password");
  std::string new_password = body.get_string("new");
  if (new_password.empty()) new_password = body.get_string("new_password");
  if (new_password.empty()) new_password = body.get_string("pass");  // 前端 api/auth.js 用 pass

  std::vector<std::string> fixes;
  if (old_password.empty()) fixes.push_back("old（原密码）不能为空");
  if (new_password.size() < 6) fixes.push_back("new（新密码）至少 6 位");
  if (new_password.size() > 128) fixes.push_back("new（新密码）最多 128 位");
  if (!fixes.empty()) {
    send_error(res, 422, "改密参数不合法", "ACC-422-001", fixes);
    finish(req, res, &ctx);
    return;
  }

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());

    std::string stored_hash;
    {
      ahdb::Stmt q(
          "SELECT password_hash FROM app_user WHERE id = ? AND status = 'active' LIMIT 1");
      q.bind(1, ctx.user_id);
      if (!q.step()) {
        send_error(res, 403, "账号不存在或已禁用", "ACC-403-001", {"联系管理员恢复账号"});
        finish(req, res, &ctx);
        return;
      }
      stored_hash = q.text(0);
    }

    // 失败也记审计（detail 只放 token_id，不含口令/哈希）
    if (!ah::verify_password(old_password, stored_hash)) {
      ah::Json detail = ah::Json::make_object();
      detail.set("token_id", ah::Json::text(ctx.token_id));
      std::string audit_err;
      ahdb::append_audit(ctx.user_id, ctx.role, "auth.password.failed", ctx.user_id,
                         detail.dump(), audit_err);
      send_error(res, 200, "原密码不正确", "ACC-401-003",
                 {"重新输入原密码（注意大小写）", "忘记原密码请联系管理员重置"});
      finish(req, res, &ctx);
      return;
    }

    const std::string now = ah::now_iso8601();
    const std::string new_hash = ah::hash_password(new_password);
    {
      ahdb::Stmt upd(
          "UPDATE app_user SET password_hash = ?, password_algo = 'pbkdf2-sha256', "
          "must_change = 0 WHERE id = ?");
      upd.bind(1, new_hash).bind(2, ctx.user_id);
      while (upd.step()) {
      }
    }

    // 撤销该用户其它令牌（保留当前 token，避免把自己踢下线）
    int64_t revoked_tokens = 0;
    {
      ahdb::Stmt rev(
          "UPDATE api_token SET revoked_at = ? WHERE user_id = ? AND id <> ? "
          "AND revoked_at = ''");
      rev.bind(1, now).bind(2, ctx.user_id).bind(3, ctx.token_id);
      while (rev.step()) {
      }
      revoked_tokens = sqlite3_changes(db_handle());
    }

    ah::Json detail = ah::Json::make_object();
    detail.set("token_id", ah::Json::text(ctx.token_id));
    detail.set("revoked_tokens", ah::Json::number(static_cast<double>(revoked_tokens)));
    std::string audit_err;
    ahdb::append_audit(ctx.user_id, ctx.role, "auth.password.changed", ctx.user_id,
                       detail.dump(), audit_err);

    ah::Json data = ah::Json::make_object();
    data.set("changed", ah::Json::boolean(true));
    send_ok(res, data);
    finish(req, res, &ctx);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("改密失败：") + e.what(), "ACC-500-001",
               {"查看服务端日志", "确认数据库可写"});
    finish(req, res, &ctx);
  }
}

void handle_options(const httplib::Request&, httplib::Response& res) { res.status = 204; }

// ------------------------------------------------------------------ 启动辅助
void print_usage() {
  std::printf(
      "AcceptanceHub server %s\n"
      "用法：accepthub-server [--db <path>] [--host <addr>] [--port <n>]\n"
      "  --db     SQLite 文件路径（默认 %s）\n"
      "  --host   监听地址（默认 %s，仅回环；DEP-B41：默认不触发防火墙提示）\n"
      "           跨机访问需显式 --host 0.0.0.0（会提示防火墙/CGNAT 注意事项）\n"
      "  --port   监听端口（默认 %d；端口被占用时明确报错退出）\n"
      "环境变量：AH_INVITE / AH_INVITE_ROLE / AH_TOKEN_TTL_HOURS / AH_DB_DIR\n",
      kVersion, kDefaultDb, kDefaultHost, kDefaultPort);
}

std::string find_db_dir(const char* argv0, std::string& err) {
  std::vector<std::string> candidates;
  const char* env_dir = std::getenv("AH_DB_DIR");
  if (env_dir && *env_dir) candidates.push_back(env_dir);
  candidates.push_back("db");

  std::error_code ec;
  std::filesystem::path exe = std::filesystem::absolute(argv0 ? argv0 : "", ec);
  if (!ec) {
    std::filesystem::path dir = exe.parent_path();
    for (int depth = 0; depth < 4 && !dir.empty(); ++depth) {
      candidates.push_back((dir / "db").string());
      std::filesystem::path parent = dir.parent_path();
      if (parent == dir) break;
      dir = parent;
    }
  }

  for (const auto& candidate : candidates) {
    std::error_code exists_ec;
    if (std::filesystem::exists(std::filesystem::path(candidate) / "001_core.sql", exists_ec)) {
      return candidate;
    }
  }
  err = "未找到 db/001_core.sql：请在仓库根目录启动，或设置环境变量 AH_DB_DIR 指向 db 目录";
  return {};
}

void on_signal(int) {
  if (g_server) g_server->stop();
}

bool parse_port(const std::string& text, int& out) {
  if (text.empty()) return false;
  char* end = nullptr;
  long value = std::strtol(text.c_str(), &end, 10);
  if (end == text.c_str() || *end != '\0' || value < 1 || value > 65535) return false;
  out = static_cast<int>(value);
  return true;
}

bool is_loopback_host(const std::string& host) {
  return host == "127.0.0.1" || host == "localhost" || host == "::1" || host == "[::1]";
}

// 启动前探测回环端口是否已被占用（只用于 --host 0.0.0.0 场景；
// 非阻塞 connect + 300ms 超时，避免启动被慢连接拖住）。
bool loopback_port_in_use(int port) {
#ifdef _WIN32
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
  SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == INVALID_SOCKET) {
    WSACleanup();
    return false;
  }
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<unsigned short>(port));
  if (InetPtonA(AF_INET, "127.0.0.1", &addr.sin_addr) != 1) {
    ::closesocket(sock);
    WSACleanup();
    return false;
  }
  u_long nonblocking = 1;
  ioctlsocket(sock, FIONBIO, &nonblocking);
  bool in_use = false;
  if (::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
    in_use = true;
  } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(sock, &writable);
    timeval timeout{0, 300000};
    if (::select(0, nullptr, &writable, nullptr, &timeout) > 0) {
      int so_error = 0;
      int len = static_cast<int>(sizeof(so_error));
      if (getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len) == 0) {
        in_use = (so_error == 0);
      }
    }
  }
  ::closesocket(sock);
  WSACleanup();
  return in_use;
#else
  int sock = ::socket(AF_INET, SOCK_STREAM, 0);
  if (sock < 0) return false;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<unsigned short>(port));
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
  const int flags = fcntl(sock, F_GETFL, 0);
  fcntl(sock, F_SETFL, flags | O_NONBLOCK);
  bool in_use = false;
  if (::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
    in_use = true;
  } else {
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(sock, &writable);
    timeval timeout{0, 300000};
    if (::select(sock + 1, nullptr, &writable, nullptr, &timeout) > 0) {
      int so_error = 0;
      socklen_t len = sizeof(so_error);
      if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_error, &len) == 0) in_use = (so_error == 0);
    }
  }
  ::close(sock);
  return in_use;
#endif
}

}  // namespace


#ifdef _WIN32
// Windows 的 argv 是 ANSI(GBK)；SQLite/文件系统需要 UTF-8。
// 不转换会导致「中文绝对路径打不开数据库」。
static std::string win_ansi_to_utf8(const char* s) {
  if (!s) return std::string();
  int wn = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
  if (wn <= 0) return std::string(s);
  std::wstring w(static_cast<size_t>(wn), L'\0');
  MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], wn);
  int un = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
  if (un <= 1) return std::string();
  std::string u(static_cast<size_t>(un - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &u[0], un, nullptr, nullptr);
  return u;
}
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
  // 把 argv 统一转成 UTF-8，后续所有路径（--db/--host/argv[0]）都用转换后的值
  std::vector<std::string> u8args;
  u8args.reserve(static_cast<size_t>(argc));
  for (int i = 0; i < argc; ++i) u8args.push_back(win_ansi_to_utf8(argv[i]));
  std::vector<char*> u8argv;
  u8argv.reserve(u8args.size());
  for (auto& a : u8args) u8argv.push_back(&a[0]);
  argv = u8argv.data();
#endif
#ifdef _WIN32
  // 控制台按 UTF-8 输出中文日志（重定向到文件时也是 UTF-8 字节）
  SetConsoleOutputCP(CP_UTF8);
#endif
  Options opt;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      print_usage();
      return 0;
    }
    if (arg == "--build-info") {
      // 供构建脚本与 CI 校验"前后端同一次构建"（DEP-B42），不打开数据库、不监听端口
      std::printf("{\"version\":\"%s\",\"build_id\":\"%s\"}\n", kVersion, kBuildId);
      return 0;
    }
    if (arg == "--version") {
      std::printf("accepthub-server %s\n", kVersion);
      return 0;
    }
    if (arg == "--db") {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "错误：--db 缺少参数\n");
        return 2;
      }
      opt.db_path = argv[++i];
    } else if (arg.rfind("--db=", 0) == 0) {
      opt.db_path = arg.substr(5);
    } else if (arg == "--host") {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "错误：--host 缺少参数\n");
        return 2;
      }
      opt.host = argv[++i];
    } else if (arg.rfind("--host=", 0) == 0) {
      opt.host = arg.substr(7);
    } else if (arg == "--port") {
      if (i + 1 >= argc || !parse_port(argv[i + 1], opt.port)) {
        std::fprintf(stderr, "错误：--port 需要 1-65535 的整数\n");
        return 2;
      }
      ++i;
    } else if (arg.rfind("--port=", 0) == 0) {
      if (!parse_port(arg.substr(7), opt.port)) {
        std::fprintf(stderr, "错误：--port 需要 1-65535 的整数\n");
        return 2;
      }
    } else {
      std::fprintf(stderr, "错误：未知参数 %s\n", arg.c_str());
      print_usage();
      return 2;
    }
  }

  g_started_ms = ah::mono_ms();

  // DEP-B41：默认只监听回环；端口被占用时明确报错退出，绝不静默换端口。
  // 回环/通配地址先做非阻塞预探测：Windows 的 SO_REUSEADDR 语义会让第二个实例
  // "bind 成功"并抢走流量，必须在启动前拦住。
  const bool wildcard_host =
      opt.host == "0.0.0.0" || opt.host == "::" || opt.host.empty();
  if ((wildcard_host || is_loopback_host(opt.host)) && loopback_port_in_use(opt.port)) {
    std::fprintf(stderr, "错误：端口 %d 已被其他进程占用（127.0.0.1:%d），未启动。\n",
                 opt.port, opt.port);
    std::fprintf(stderr, "  处理：改用其它端口（--port <n>），或停止占用进程后重试。\n");
    return 1;
  }

  std::string err;
  const std::string db_dir = find_db_dir(argc > 0 ? argv[0] : nullptr, err);
  if (db_dir.empty()) {
    std::fprintf(stderr, "错误：%s\n", err.c_str());
    return 1;
  }
  if (!ahdb::open(opt.db_path, err)) {
    std::fprintf(stderr, "错误：打开数据库失败：%s\n", err.c_str());
    return 1;
  }

  std::vector<std::string> applied;
  const std::vector<std::string> migrations = {"001_core.sql", "002_auth.sql", "004_workflow.sql", "003_perf_index.sql", "005_projects.sql", "006_guards.sql", "007_signature.sql", "008_profile.sql", "009_tenant.sql", "010_quota.sql", "011_ops.sql"};
  if (!ahdb::migrate(db_dir, migrations, applied, err)) {
    std::fprintf(stderr, "错误：%s\n", err.c_str());
    ahdb::close();
    return 1;
  }

  bool has_env_invite = false;
  const char* env_invite = std::getenv("AH_INVITE");
  if (env_invite && *env_invite) has_env_invite = true;
  int64_t invite_count = 0;
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ahdb::Stmt q("SELECT COUNT(*) FROM invite_code");
    if (q.step()) invite_count = q.integer(0);
  } catch (const std::exception&) {
  }

  std::printf("AcceptanceHub server %s  (build %s)\n", kVersion, kBuildId);
  std::printf("  db      : %s\n", opt.db_path.c_str());
  std::printf("  listen  : %s:%d\n", opt.host.c_str(), opt.port);
  std::printf("  migrate :");
  for (const auto& name : applied) std::printf(" %s", name.c_str());
  std::printf("\n");
  if (has_env_invite) {
    std::printf("  invite  : 环境变量 AH_INVITE 已配置\n");
  } else if (invite_count > 0) {
    std::printf("  invite  : invite_code 表已有 %lld 条（未配置 AH_INVITE）\n",
                static_cast<long long>(invite_count));
  } else {
    std::printf("  invite  : [warn] 未配置 AH_INVITE 且 invite_code 为空，注册会被拒绝\n");
  }
  std::fflush(stdout);

  httplib::Server svr;
  g_server = &svr;
  // 端口独占：默认 SO_REUSEADDR 会让第二个实例"绑定成功"并抢走流量，
  // 与 DEP-B41"端口占用必须报错退出"冲突。Windows 用 SO_EXCLUSIVEADDRUSE。
  svr.set_socket_options([](auto sock) {
#ifdef _WIN32
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
               reinterpret_cast<const char*>(&one), sizeof(one));
#else
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
  });

  svr.set_payload_max_length(8 * 1024 * 1024);
  svr.set_read_timeout(30, 0);
  svr.set_write_timeout(30, 0);

  svr.Get("/api/v1/health", handle_health);
  svr.Post("/api/v1/auth/register", handle_register);
  svr.Post("/api/v1/auth/login", handle_login);
  svr.Get("/api/v1/auth/me", handle_me);
  svr.Post("/api/v1/auth/logout", handle_logout);
  svr.Post("/api/v1/auth/password", handle_password);

  // D1 业务路由（工单 / 交接 / 测试资料 / 证据 / 复核）
  mount_orders(svr);
  mount_intake(svr);
  mount_evidence(svr);
  mount_review(svr);
  // D2 项目与授权（项目 / 成员 / 候选版本）
  mount_projects(svr);
  mount_signature(svr);
  mount_profile(svr);
  mount_audit(svr);
  mount_tenant(svr);
  mount_quota(svr);
  mount_ops(svr);

  svr.Options(R"(.*)", handle_options);

  svr.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
    t_audited = false;
    // 限流：优先按令牌（已登录），否则按 IP；健康检查与指标不参与（探活不能被限死）
    const long long limit = rate_limit_per_min();
    if (limit > 0 && req.path != "/api/v1/health" && req.path != "/api/v1/ops/health") {
      const AuthContext ctx = auth::authenticate(req);
      // 匿名按 IP 计数：同 NAT 后多人会共享一个桶，给 4 倍额度避免互相拖累（WB2-07）。
      // 但认证类接口（登录/注册/改密）不享受放宽，且未认证也按基础额度限流（BB4-F03）：
      // 否则攻击者可以无限次尝试口令。
      const bool is_auth_path = req.path.rfind("/api/v1/auth/", 0) == 0;
      const std::string key = ctx.ok ? ("u:" + ctx.user_id) : ("ip:" + req.remote_addr);
      const long long eff_limit = (ctx.ok && !is_auth_path) ? limit
                                                           : (is_auth_path ? limit : (limit * 4));
      const int wait = rate_limit_hit(key, eff_limit);
      if (wait > 0) {
        res.status = 429;
        res.set_header("Retry-After", std::to_string(wait));
        res.set_content(
            "{\"ok\":false,\"error\":\"请求过于频繁：每分钟上限 " + std::to_string(limit) +
                " 次，请稍后重试\",\"code\":\"ACC-429-002\","
                "\"fixes\":[\"降低请求频率\",\"批量操作请合并或分批\","
                "\"需要更高额度请联系平台管理员调整 AH_RATE_LIMIT\"]}",
            "application/json; charset=utf-8");
        return httplib::Server::HandlerResponse::Handled;
      }
    }
    return httplib::Server::HandlerResponse::Unhandled;
  });

  svr.set_post_routing_handler([](const httplib::Request& req, httplib::Response& res) {
    if (!t_audited) {
      // 走 finish()：它会兜底解析令牌，避免业务模块的请求被记成 anonymous
      // （配额/限流依赖审计里的 actor 归因，anonymous 会导致用量系统性偏低）
      finish(req, res, nullptr);
    }
    res.set_header("Access-Control-Allow-Origin", "*");
    res.set_header("Access-Control-Allow-Headers", "Content-Type, Authorization");
    res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    res.set_header("X-Content-Type-Options", "nosniff");
  });

  svr.set_error_handler([](const httplib::Request&, httplib::Response& res) {
    if (res.body.rfind("{\"ok\"", 0) == 0) return;  // 已是统一错误体
    const int status = res.status;
    std::string message = "请求失败";
    std::string code = "ACC-400-002";
    if (status == 404) {
      message = "接口不存在";
      code = "ACC-404-001";
    } else if (status == 405) {
      message = "请求方法不允许";
      code = "ACC-405-001";
    } else if (status == 413) {
      message = "请求体过大";
      code = "ACC-413-001";
    } else if (status == 400) {
      message = "请求格式错误";
      code = "ACC-400-001";
    }
    send_error(res, status, message, code, {"核对路径与请求方法（见 API 契约 D1）"});
  });

  svr.set_exception_handler([](const httplib::Request& req, httplib::Response& res,
                               std::exception_ptr ep) {
    std::string detail = "unknown";
    if (ep) {
      try {
        std::rethrow_exception(ep);
      } catch (const std::exception& e) {
        detail = e.what();
      } catch (...) {
      }
    }
    std::fprintf(stderr, "[error] %s %s: %s\n", req.method.c_str(), req.path.c_str(),
                 detail.c_str());
    send_error(res, 500, "服务器内部错误", "ACC-500-001",
               {"稍后重试", "携带请求时间联系管理员"});
    finish(req, res, nullptr);
  });

  svr.set_logger([](const httplib::Request& req, const httplib::Response& res) {
    std::printf("[http] %s %s -> %d\n", req.method.c_str(), req.path.c_str(), res.status);
    std::fflush(stdout);
  });

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  if (!svr.bind_to_port(opt.host.c_str(), opt.port)) {
    const bool probe_now = wildcard_host || is_loopback_host(opt.host);
    if (probe_now && loopback_port_in_use(opt.port)) {
      std::fprintf(stderr, "错误：端口 %d 已被其他进程占用，未启动。\n", opt.port);
    } else {
      std::fprintf(stderr, "错误：无法绑定 %s:%d（端口被占用或无权限），未启动。\n",
                   opt.host.c_str(), opt.port);
    }
    std::fprintf(stderr, "  处理：改用其它端口（--port <n>），或停止占用进程后重试。\n");
    ahdb::close();
    return 1;
  }

  if (!is_loopback_host(opt.host)) {
    std::printf("[warn] --host %s 为非回环地址，可能触发 Windows 防火墙入站提示。\n",
                opt.host.c_str());
    std::printf("[warn] 默认应只监听 127.0.0.1（DEP-B41）；确需放行（管理员执行）：\n");
    std::printf(
        "       netsh advfirewall firewall add rule name=\"AcceptanceHub %d\" dir=in "
        "action=allow protocol=TCP localport=%d\n",
        opt.port, opt.port);
    std::printf(
        "[warn] 策略托管的机器需 IT 在域级别放行，或用 Tailscale / NAS 反代到 "
        "127.0.0.1:%d。\n",
        opt.port);
  }

  std::printf("[accepthub] listening on http://%s:%d  (%s)\n", opt.host.c_str(), opt.port,
              is_loopback_host(opt.host) ? "loopback only, no firewall prompt"
                                         : "LAN mode: firewall rule may be required");
  std::fflush(stdout);

  const bool listened = svr.listen_after_bind();
  if (!listened) {
    std::fprintf(stderr, "错误：监听 %s:%d 失败，服务退出。\n", opt.host.c_str(), opt.port);
    ahdb::close();
    return 1;
  }

  ahdb::close();
  std::printf("[exit] server stopped\n");
  return 0;
}
