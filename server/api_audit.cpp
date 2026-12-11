// api_audit.cpp — 审计查询 / 链路复核（契约 §8，WB-03）
//
// 路由：
//   GET /api/v1/audit?target=&actor=&action=&cursor=&limit=50
//   GET /api/v1/audit/verify
//   GET /api/v1/audit/{seq}
//
// 不变量：
//   1) 本文件只读 audit_event，绝不写审计（否则查一次就污染链）；
//   2) 游标 = base64(seq)，倒序（seq DESC），不用 offset；
//   3) verify 的 canonical 与 scripts/verify-audit.py 逐字节一致：
//      json.dumps({seq,prev_hash,at,actor,role,action,target,detail,server_at},
//                 ensure_ascii=False, sort_keys=True, separators=(",", ":"))
//      键序：action, actor, at, detail, prev_hash, role, seq, server_at, target；
//      中文原样 UTF-8，不转 \uXXXX，无空格；
//   4) verify 按 seq 分批读（每批 5000 行），不一次性把全表读进内存；
//   5) 权限：admin/qs 全部；dev/wb/bb 仅 actor=自己 或 target∈自己参与的项目
//      （project_member 活跃行）；client 403。
#include "api_audit.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

#include "auth.h"
#include "db.h"
#include "util.h"

namespace {

using ah::Json;

constexpr int kDefaultLimit = 50;
constexpr int kMaxLimit = 200;
constexpr int kVerifyBatch = 5000;
constexpr size_t kMaxProblems = 100;

// ------------------------------------------------------------------ 响应
void send_json(httplib::Response& res, int status, const Json& body) {
  res.status = status;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

void send_error(httplib::Response& res, int status, const std::string& error,
                const std::string& code, const std::vector<std::string>& fixes) {
  Json body = Json::make_object();
  body.set("ok", Json::boolean(false));
  body.set("error", Json::text(error));
  body.set("code", Json::text(code));
  Json arr = Json::make_array();
  for (const auto& fix : fixes) arr.push(Json::text(fix));
  body.set("fixes", arr);
  send_json(res, status, body);
}

void send_ok(httplib::Response& res, const Json& data) {
  Json body = Json::make_object();
  body.set("ok", Json::boolean(true));
  body.set("data", data);
  send_json(res, 200, body);
}

void auth_error(httplib::Response& res, const AuthContext& ctx) {
  int status = 401;
  if (ctx.code == "ACC-403-001") status = 403;
  if (!ctx.code.empty() && ctx.code.rfind("ACC-5", 0) == 0) status = 500;
  send_error(res, status, ctx.error.empty() ? "令牌缺失或无效" : ctx.error,
             ctx.code.empty() ? "ACC-401-001" : ctx.code,
             {"在 Authorization: Bearer <token> 中携带有效令牌",
              "确认令牌未撤销、未过期", "重新调用 POST /api/v1/auth/login"});
}

// ------------------------------------------------------------------ base64（游标）
// 游标只编码十进制 seq；标准字母表即 URL 安全（数字 ASCII 不会产生 + /）。
std::string b64_encode(const std::string& raw) {
  static const char* tbl =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  while (i + 2 < raw.size()) {
    uint32_t n = (static_cast<uint32_t>(static_cast<unsigned char>(raw[i])) << 16) |
                 (static_cast<uint32_t>(static_cast<unsigned char>(raw[i + 1])) << 8) |
                 static_cast<uint32_t>(static_cast<unsigned char>(raw[i + 2]));
    out.push_back(tbl[(n >> 18) & 0x3F]);
    out.push_back(tbl[(n >> 12) & 0x3F]);
    out.push_back(tbl[(n >> 6) & 0x3F]);
    out.push_back(tbl[n & 0x3F]);
    i += 3;
  }
  if (i + 1 == raw.size()) {
    uint32_t n = static_cast<uint32_t>(static_cast<unsigned char>(raw[i])) << 16;
    out.push_back(tbl[(n >> 18) & 0x3F]);
    out.push_back(tbl[(n >> 12) & 0x3F]);
    out += "==";
  } else if (i + 2 == raw.size()) {
    uint32_t n = (static_cast<uint32_t>(static_cast<unsigned char>(raw[i])) << 16) |
                 (static_cast<uint32_t>(static_cast<unsigned char>(raw[i + 1])) << 8);
    out.push_back(tbl[(n >> 18) & 0x3F]);
    out.push_back(tbl[(n >> 12) & 0x3F]);
    out.push_back(tbl[(n >> 6) & 0x3F]);
    out.push_back('=');
  }
  return out;
}

bool b64_decode(const std::string& text, std::string& raw) {
  auto decode_char = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
  };
  std::string clean;
  for (char c : text) {
    if (std::isspace(static_cast<unsigned char>(c))) continue;
    clean.push_back(c);
  }
  while (!clean.empty() && clean.back() == '=') clean.pop_back();
  if (clean.size() % 4 == 1) return false;
  raw.clear();
  uint32_t buffer = 0;
  int bits = 0;
  for (char c : clean) {
    int v = decode_char(c);
    if (v < 0) return false;
    buffer = (buffer << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      raw.push_back(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  return true;
}

bool parse_cursor(const std::string& cursor, int64_t& seq) {
  std::string raw;
  if (!b64_decode(cursor, raw) || raw.empty() || raw.size() > 18) return false;
  for (char c : raw) {
    if (c < '0' || c > '9') return false;
  }
  try {
    size_t used = 0;
    long long value = std::stoll(raw, &used);
    if (used != raw.size() || value <= 0) return false;
    seq = static_cast<int64_t>(value);
    return true;
  } catch (...) {
    return false;
  }
}

// ------------------------------------------------------------------ 查询参数
struct Scope {
  bool full = false;       // admin/qs：可查全部
  std::string user_id;     // dev/wb/bb：actor 或项目边界
};

struct Filters {
  std::string target;
  std::string actor;
  std::string action;
};

struct Bind {
  bool is_number = false;
  int64_t number = 0;
  std::string text;
};

Bind num_bind(int64_t v) {
  Bind b;
  b.is_number = true;
  b.number = v;
  return b;
}

Bind txt_bind(const std::string& v) {
  Bind b;
  b.text = v;
  return b;
}

void bind_all(ahdb::Stmt& stmt, const std::vector<Bind>& binds) {
  int index = 1;
  for (const auto& b : binds) {
    if (b.is_number) {
      stmt.bind(index++, b.number);
    } else {
      stmt.bind(index++, b.text);
    }
  }
}

std::string build_where(const Filters& f, const Scope& scope, std::vector<Bind>& binds,
                        bool with_cursor, int64_t cursor) {
  std::string where = " WHERE 1=1";
  if (!f.target.empty()) {
    where += " AND target = ?";
    binds.push_back(txt_bind(f.target));
  }
  if (!f.actor.empty()) {
    where += " AND actor = ?";
    binds.push_back(txt_bind(f.actor));
  }
  if (!f.action.empty()) {
    where += " AND action = ?";
    binds.push_back(txt_bind(f.action));
  }
  if (!scope.full) {
    // 项目边界以 project_member 活跃行判定（软删除行 deleted_at<>'' 不算成员）
    where +=
        " AND (actor = ? OR target IN (SELECT project_id FROM project_member "
        "WHERE user_id = ? AND deleted_at = ''))";
    binds.push_back(txt_bind(scope.user_id));
    binds.push_back(txt_bind(scope.user_id));
  }
  if (with_cursor) {
    where += " AND seq < ?";
    binds.push_back(num_bind(cursor));
  }
  return where;
}

std::string param_or_empty(const httplib::Request& req, const char* name) {
  if (!req.has_param(name)) return "";
  return ah::trim(req.get_param_value(name));
}

// ------------------------------------------------------------------ 行 ↔ JSON
struct AuditRow {
  int64_t seq = 0;
  std::string prev_hash;
  std::string hash;
  std::string at;
  std::string actor;
  std::string role;
  std::string action;
  std::string target;
  std::string detail;
  std::string server_at;
};

AuditRow read_row(const ahdb::Stmt& stmt) {
  AuditRow r;
  r.seq = stmt.integer(0);
  r.prev_hash = stmt.text(1);
  r.hash = stmt.text(2);
  r.at = stmt.text(3);
  r.actor = stmt.text(4);
  r.role = stmt.text(5);
  r.action = stmt.text(6);
  r.target = stmt.text(7);
  r.detail = stmt.text(8);
  r.server_at = stmt.text(9);
  return r;
}

Json row_json(const AuditRow& r) {
  Json item = Json::make_object();
  item.set("seq", Json::number(static_cast<double>(r.seq)));
  item.set("at", Json::text(r.at));
  item.set("actor", Json::text(r.actor));
  item.set("role", Json::text(r.role));
  item.set("action", Json::text(r.action));
  item.set("target", Json::text(r.target));
  item.set("detail", Json::text(r.detail));
  item.set("hash", Json::text(r.hash));
  item.set("prev_hash", Json::text(r.prev_hash));
  return item;
}

// ------------------------------------------------------------------ canonical / verify
// 与 scripts/verify-audit.py 的 canonical 逐字节一致。
std::string canonical_json(const AuditRow& r) {
  const auto jstr = [](const std::string& value) {
    // ah::Json 的字符串转义规则与 Python json.dumps(ensure_ascii=False) 一致：
    // 只转义 " \ 和 <0x20 控制字符；中文原样 UTF-8。
    return Json::text(value).dump();
  };
  return "{\"action\":" + jstr(r.action) +
         ",\"actor\":" + jstr(r.actor) +
         ",\"at\":" + jstr(r.at) +
         ",\"detail\":" + jstr(r.detail) +
         ",\"prev_hash\":" + jstr(r.prev_hash) +
         ",\"role\":" + jstr(r.role) +
         ",\"seq\":" + std::to_string(r.seq) +
         ",\"server_at\":" + jstr(r.server_at) +
         ",\"target\":" + jstr(r.target) + "}";
}

bool target_visible_to_user(const std::string& user_id, const std::string& target) {
  if (user_id.empty() || target.empty()) return false;
  ahdb::Stmt st(
      "SELECT 1 FROM project_member WHERE user_id = ? AND project_id = ? "
      "AND deleted_at = '' LIMIT 1");
  st.bind(1, user_id).bind(2, target);
  return st.step();
}

bool can_view_row(const Scope& scope, const AuditRow& row) {
  if (scope.full) return true;
  if (row.actor == scope.user_id) return true;
  return target_visible_to_user(scope.user_id, row.target);
}

// ------------------------------------------------------------------ handlers
void handle_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    auth_error(res, ctx);
    return;
  }
  if (ctx.role == "client") {
    send_error(res, 403, "client（甲方只读）不能查看审计日志", "ACC-403-001",
               {"审计查询仅对 admin/qs/dev/wb/bb 开放",
                "甲方请通过验收报告查看结论与追溯摘要"});
    return;
  }

  Scope scope;
  scope.full = (ctx.role == "admin" || ctx.role == "qs");
  scope.user_id = ctx.user_id;
  if (!scope.full && ctx.role != "dev" && ctx.role != "wb" && ctx.role != "bb") {
    send_error(res, 403, "当前角色不能查看审计日志", "ACC-403-001",
               {"仅 admin/qs 可查全部；dev/wb/bb 仅能查本人或参与项目"});
    return;
  }

  Filters filters;
  filters.target = param_or_empty(req, "target");
  filters.actor = param_or_empty(req, "actor");
  filters.action = param_or_empty(req, "action");

  int limit = kDefaultLimit;
  {
    const std::string raw = param_or_empty(req, "limit");
    if (!raw.empty()) {
      try {
        size_t used = 0;
        long long v = std::stoll(raw, &used);
        if (used == raw.size() && v > 0) limit = static_cast<int>(v);
      } catch (...) {
      }
    }
  }
  limit = std::max(1, std::min(limit, kMaxLimit));

  int64_t cursor = 0;
  const std::string cursor_raw = param_or_empty(req, "cursor");
  if (!cursor_raw.empty()) {
    if (!parse_cursor(cursor_raw, cursor)) {
      send_error(res, 400, "cursor 不是合法的 base64(seq)", "ACC-400-001",
                 {"cursor 取自上一页响应的 next_cursor，不要手写",
                  "分页为倒序：只接受上一页最后一条的 seq"});
      return;
    }
  }

  const std::string select_cols =
      "SELECT seq, prev_hash, hash, at, actor, role, action, target, detail, server_at "
      "FROM audit_event";

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());

    int64_t total = 0;
    {
      std::vector<Bind> binds;
      const std::string where = build_where(filters, scope, binds, false, 0);
      ahdb::Stmt st("SELECT COUNT(*) FROM audit_event" + where);
      bind_all(st, binds);
      if (st.step()) total = st.integer(0);
    }

    std::vector<Bind> binds;
    std::string sql = select_cols + build_where(filters, scope, binds, cursor > 0, cursor);
    sql += " ORDER BY seq DESC LIMIT ?";
    binds.push_back(num_bind(static_cast<int64_t>(limit) + 1));

    ahdb::Stmt st(sql);
    bind_all(st, binds);

    std::vector<AuditRow> rows;
    while (st.step()) {
      rows.push_back(read_row(st));
      if (static_cast<int>(rows.size()) >= limit + 1) break;
    }

    bool has_more = static_cast<int>(rows.size()) > limit;
    if (has_more) rows.resize(static_cast<size_t>(limit));

    Json items = Json::make_array();
    for (const auto& r : rows) items.push(row_json(r));

    Json body = Json::make_object();
    body.set("ok", Json::boolean(true));
    body.set("items", items);
    body.set("next_cursor", Json::text(has_more && !rows.empty() ? b64_encode(std::to_string(rows.back().seq))
                                                                 : std::string()));
    body.set("total", Json::number(static_cast<double>(total)));
    body.set("limit", Json::number(static_cast<double>(limit)));
    send_json(res, 200, body);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("审计查询失败：") + e.what(), "ACC-500-001",
               {"检查数据库是否可读", "查看服务端日志"});
  }
}

void handle_get_one(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    auth_error(res, ctx);
    return;
  }
  if (ctx.role == "client") {
    send_error(res, 403, "client（甲方只读）不能查看审计日志", "ACC-403-001",
               {"审计查询仅对 admin/qs/dev/wb/bb 开放"});
    return;
  }

  Scope scope;
  scope.full = (ctx.role == "admin" || ctx.role == "qs");
  scope.user_id = ctx.user_id;
  if (!scope.full && ctx.role != "dev" && ctx.role != "wb" && ctx.role != "bb") {
    send_error(res, 403, "当前角色不能查看审计日志", "ACC-403-001",
               {"仅 admin/qs 可查全部；dev/wb/bb 仅能查本人或参与项目"});
    return;
  }

  const std::string raw = req.matches.size() > 1 ? req.matches[1].str() : "";
  int64_t seq = 0;
  try {
    size_t used = 0;
    long long v = std::stoll(raw, &used);
    if (used != raw.size() || v <= 0) throw std::runtime_error("bad seq");
    seq = static_cast<int64_t>(v);
  } catch (...) {
    send_error(res, 400, "seq 必须是正整数", "ACC-400-001", {"例如 GET /api/v1/audit/12"});
    return;
  }

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ahdb::Stmt st(
        "SELECT seq, prev_hash, hash, at, actor, role, action, target, detail, server_at "
        "FROM audit_event WHERE seq = ? LIMIT 1");
    st.bind(1, seq);
    if (!st.step()) {
      send_error(res, 404, "审计事件不存在", "ACC-404-001",
                 {"确认 seq 来自 GET /api/v1/audit 的 items[].seq"});
      return;
    }
    AuditRow row = read_row(st);
    if (!can_view_row(scope, row)) {
      // 不区分「不存在」与「无权」，避免按 seq 探测他人事件
      send_error(res, 404, "审计事件不存在或不在你的可查范围", "ACC-404-001",
                 {"dev/wb/bb 只能查 actor=本人 或 target 属于自己参与的项目",
                  "需要全量追溯请联系 admin/qs"});
      return;
    }
    Json body = row_json(row);
    body.set("ok", Json::boolean(true));
    send_json(res, 200, body);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("审计查询失败：") + e.what(), "ACC-500-001",
               {"检查数据库是否可读", "查看服务端日志"});
  }
}

void handle_verify(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    auth_error(res, ctx);
    return;
  }
  if (ctx.role == "client") {
    send_error(res, 403, "client（甲方只读）不能触发审计链复核", "ACC-403-001",
               {"审计链复核仅对 admin/qs 开放"});
    return;
  }
  // 全链复核返回的是全局链状态（事件总数/尾哈希/断裂点），无法按 actor/target 收敛，
  // 因此只对能查全量的 admin/qs 开放；dev/wb/bb 仍可查各自范围内的审计明细。
  if (ctx.role != "admin" && ctx.role != "qs") {
    send_error(res, 403, "当前角色不能触发全链复核", "ACC-403-001",
               {"全链复核对 admin/qs 开放",
                "dev/wb/bb 可查本人或参与项目的审计明细；需要全局链路结论请联系验收方"});
    return;
  }

  try {
    const std::string prev_zero(64, '0');
    std::string expected_prev = prev_zero;
    int64_t expected_seq = -1;  // 未初始化：与 verify-audit.py 一样，以首条 seq 为起点
    int64_t last_seq = 0;
    int64_t events = 0;
    std::string tail_hash;
    bool ok = true;
    bool broken = false;
    int64_t broken_at = 0;
    Json problems = Json::make_array();
    size_t problem_count = 0;

    auto add_problem = [&](int64_t seq, const std::string& text) {
      ok = false;
      if (!broken) {
        broken = true;
        broken_at = seq;
      }
      if (problem_count < kMaxProblems) {
        problems.push(Json::text(text));
      }
      ++problem_count;
    };

    // 分批读：每批 5000 行，读完后释放锁再复算，避免长时间阻塞写入。
    while (true) {
      std::vector<AuditRow> batch;
      {
        std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
        ahdb::Stmt st(
            "SELECT seq, prev_hash, hash, at, actor, role, action, target, detail, server_at "
            "FROM audit_event WHERE seq > ? ORDER BY seq ASC LIMIT ?");
        st.bind(1, last_seq).bind(2, static_cast<int64_t>(kVerifyBatch));
        while (st.step()) batch.push_back(read_row(st));
      }
      if (batch.empty()) break;

      for (const auto& r : batch) {
        if (expected_seq < 0) expected_seq = r.seq;
        if (r.seq != expected_seq) {
          add_problem(r.seq, "seq 不连续：期望 " + std::to_string(expected_seq) + "，实际 " +
                                 std::to_string(r.seq));
        }
        if (r.prev_hash != expected_prev) {
          add_problem(r.seq, "seq=" + std::to_string(r.seq) + " prev_hash 断裂");
        }
        const std::string calc = ah::sha256_hex(canonical_json(r));
        if (calc != r.hash) {
          add_problem(r.seq,
                      "seq=" + std::to_string(r.seq) + " 哈希不匹配（记录被修改？）");
        }
        expected_prev = r.hash;  // 与参考实现一致：链以「记录里存的 hash」继续
        expected_seq = r.seq + 1;
        last_seq = r.seq;
        tail_hash = r.hash;
        ++events;
      }
    }

    if (events == 0) {
      ok = false;
      problems.push(Json::text("没有任何审计事件"));
      problem_count = 1;
      tail_hash.clear();
    }

    Json data = Json::make_object();
    data.set("events", Json::number(static_cast<double>(events)));
    data.set("tail_hash", Json::text(tail_hash));
    data.set("ok", Json::boolean(ok));
    if (broken) {
      data.set("broken_at", Json::number(static_cast<double>(broken_at)));
    } else {
      data.set("broken_at", Json::null());
    }
    data.set("problems", problems);
    data.set("problems_total", Json::number(static_cast<double>(problem_count)));
    // 顶层 ok 必须跟随链状态（BB4-F04）：否则只检查顶层 ok 的客户端会把「链断」当成通过
    if (!ok) {
      // 用本文件的 Json 风格（make_array/push）
      Json fixes = Json::make_array();
      fixes.push(Json::text("按 broken_at 定位第一条不匹配的记录"));
      fixes.push(Json::text("若确认被篡改，按备份恢复并保留现场"));
      fixes.push(Json::text("运行 python scripts/verify-audit.py 交叉验证"));
      Json body = Json::make_object();
      body.set("ok", Json::boolean(false));
      body.set("error", Json::text("审计链断裂"));
      body.set("code", Json::text("ACC-409-003"));
      body.set("fixes", fixes);
      body.set("data", data);
      res.status = 409;
      res.set_content(body.dump(), "application/json; charset=utf-8");
      return;
    }
    send_ok(res, data);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("审计链复核失败：") + e.what(), "ACC-500-001",
               {"检查数据库是否可读", "运行 python scripts/verify-audit.py 交叉验证"});
  }
}

}  // namespace

void mount_audit(httplib::Server& svr) {
  // verify 必须先于 /{seq} 注册（且 /{seq} 只匹配纯数字，避免吞掉 verify）
  svr.Get(R"(/api/v1/audit/verify)", handle_verify);
  svr.Get(R"(/api/v1/audit/([0-9]+))", handle_get_one);
  svr.Get(R"(/api/v1/audit)", handle_list);
}
