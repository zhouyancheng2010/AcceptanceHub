// store.cpp — D1 业务 API 的 SQL 访问层实现
//
// 约定：
//   * DB 句柄由骨架 db.h 的 sqlite3* db_handle() 提供（已开 WAL / foreign_keys）。
//   * 每次写操作 = 一个 IMMEDIATE 事务 + 业务 UPDATE/INSERT + order_event + audit_event。
//   * 所有跨项目读取都带 project_id IN (token.projects)，越权按 404 处理。
//   * 所有公共入口持 ahdb::mutex()（recursive），保证单连接上的事务与审计链串行。
#include "store.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "db.h"
#include "tenant.h"
#include "third_party/sha256.h"

namespace fs = std::filesystem;

namespace ahbiz {
namespace {

// ================================================================== JSON
void append_utf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

void dump_string(std::string& out, const std::string& s) {
  static const char* hex = "0123456789abcdef";
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(hex[(c >> 4) & 0xF]);
          out.push_back(hex[c & 0xF]);
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

class JsonParser {
 public:
  JsonParser(const std::string& text, size_t max_depth)
      : text_(text), max_depth_(max_depth) {}

  bool parse(Json& out, std::string& error) {
    skip_ws();
    if (!parse_value(out, 0)) {
      error = error_.empty() ? "JSON 语法错误" : error_;
      return false;
    }
    skip_ws();
    if (pos_ != text_.size()) {
      error = "JSON 末尾存在多余字符（位置 " + std::to_string(pos_) + "）";
      return false;
    }
    return true;
  }

 private:
  void skip_ws() {
    while (pos_ < text_.size()) {
      char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else {
        break;
      }
    }
  }
  bool fail(const std::string& msg) {
    if (error_.empty()) error_ = msg + "（位置 " + std::to_string(pos_) + "）";
    return false;
  }
  bool consume(char c) {
    if (pos_ < text_.size() && text_[pos_] == c) {
      ++pos_;
      return true;
    }
    return false;
  }
  bool parse_value(Json& out, size_t depth) {
    if (depth > max_depth_) return fail("JSON 嵌套过深");
    skip_ws();
    if (pos_ >= text_.size()) return fail("JSON 意外结束");
    char c = text_[pos_];
    if (c == '{') return parse_object(out, depth);
    if (c == '[') return parse_array(out, depth);
    if (c == '"') {
      std::string s;
      if (!parse_string(s)) return false;
      out = Json(std::move(s));
      return true;
    }
    if (c == 't') {
      if (text_.compare(pos_, 4, "true") == 0) {
        pos_ += 4;
        out = Json(true);
        return true;
      }
      return fail("非法字面量");
    }
    if (c == 'f') {
      if (text_.compare(pos_, 5, "false") == 0) {
        pos_ += 5;
        out = Json(false);
        return true;
      }
      return fail("非法字面量");
    }
    if (c == 'n') {
      if (text_.compare(pos_, 4, "null") == 0) {
        pos_ += 4;
        out = Json();
        return true;
      }
      return fail("非法字面量");
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out);
    return fail("非法 JSON 字符");
  }
  bool parse_number(Json& out) {
    size_t start = pos_;
    if (text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size()) return fail("数字不完整");
    if (text_[pos_] == '0') {
      ++pos_;
    } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
      while (pos_ < text_.size() &&
             std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
        ++pos_;
      }
    } else {
      return fail("数字格式错误");
    }
    bool is_real = false;
    if (pos_ < text_.size() && text_[pos_] == '.') {
      is_real = true;
      ++pos_;
      if (pos_ >= text_.size() ||
          !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
        return fail("小数部分缺失");
      }
      while (pos_ < text_.size() &&
             std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
        ++pos_;
      }
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      is_real = true;
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      if (pos_ >= text_.size() ||
          !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
        return fail("指数部分缺失");
      }
      while (pos_ < text_.size() &&
             std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
        ++pos_;
      }
    }
    std::string num = text_.substr(start, pos_ - start);
    try {
      if (!is_real) {
        out = Json(static_cast<int64_t>(std::stoll(num)));
      } else {
        out = Json(std::stod(num));
      }
    } catch (...) {
      return fail("数字超出范围");
    }
    return true;
  }
  bool parse_string(std::string& out) {
    if (!consume('"')) return fail("字符串缺少引号");
    out.clear();
    while (pos_ < text_.size()) {
      unsigned char c = static_cast<unsigned char>(text_[pos_++]);
      if (c == '"') return true;
      if (c == '\\') {
        if (pos_ >= text_.size()) return fail("转义不完整");
        char e = text_[pos_++];
        switch (e) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            uint32_t cp = 0;
            if (!parse_hex4(cp)) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              if (pos_ + 1 < text_.size() && text_[pos_] == '\\' &&
                  text_[pos_ + 1] == 'u') {
                pos_ += 2;
                uint32_t low = 0;
                if (!parse_hex4(low)) return false;
                if (low < 0xDC00 || low > 0xDFFF) return fail("非法 UTF-16 代理对");
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
              } else {
                return fail("缺少 UTF-16 低位代理");
              }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
              return fail("非法 UTF-16 低位代理");
            }
            append_utf8(out, cp);
            break;
          }
          default:
            return fail("非法转义");
        }
      } else if (c < 0x20) {
        return fail("字符串包含未转义控制字符");
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
    return fail("字符串未闭合");
  }
  bool parse_hex4(uint32_t& out) {
    if (pos_ + 4 > text_.size()) return fail("\\u 转义不完整");
    out = 0;
    for (int i = 0; i < 4; ++i) {
      char c = text_[pos_++];
      out <<= 4;
      if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(c - 'A' + 10);
      else return fail("\\u 含非十六进制字符");
    }
    return true;
  }
  bool parse_array(Json& out, size_t depth) {
    consume('[');
    out = Json::array();
    skip_ws();
    if (consume(']')) return true;
    while (true) {
      Json item;
      if (!parse_value(item, depth + 1)) return false;
      out.push_back(std::move(item));
      skip_ws();
      if (consume(']')) return true;
      if (!consume(',')) return fail("数组缺少逗号");
      skip_ws();
    }
  }
  bool parse_object(Json& out, size_t depth) {
    consume('{');
    out = Json::object();
    skip_ws();
    if (consume('}')) return true;
    while (true) {
      skip_ws();
      std::string key;
      if (pos_ >= text_.size() || text_[pos_] != '"') return fail("对象键必须是字符串");
      if (!parse_string(key)) return false;
      skip_ws();
      if (!consume(':')) return fail("对象缺少冒号");
      Json value;
      if (!parse_value(value, depth + 1)) return false;
      out.set(key, std::move(value));
      skip_ws();
      if (consume('}')) return true;
      if (!consume(',')) return fail("对象缺少逗号");
      skip_ws();
    }
  }

  const std::string& text_;
  size_t pos_ = 0;
  size_t max_depth_;
  std::string error_;
};

// ================================================================== 小工具
std::string local_now_utc() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()) %
            1000;
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                tm.tm_min, tm.tm_sec, static_cast<int>(ms.count()));
  return std::string(buf);
}

std::string now_iso(Error& error) {
  sqlite3* db = db_handle();
  if (!db) {
    error = make_error(500, "ACC-500-001", "数据库未初始化");
    return "";
  }
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db, "SELECT strftime('%Y-%m-%dT%H:%M:%fZ','now')", -1,
                         &st, nullptr) != SQLITE_OK) {
    error = make_error(500, "ACC-500-001", sqlite3_errmsg(db));
    return "";
  }
  std::string out = local_now_utc();
  if (sqlite3_step(st) == SQLITE_ROW) {
    const unsigned char* p = sqlite3_column_text(st, 0);
    if (p) out = reinterpret_cast<const char*>(p);
  }
  sqlite3_finalize(st);
  return out;
}

bool exec_sql(const std::string& sql, Error& error) {
  sqlite3* db = db_handle();
  if (!db) {
    error = make_error(500, "ACC-500-001", "数据库未初始化");
    return false;
  }
  char* msg = nullptr;
  if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
    error = make_error(500, "ACC-500-001",
                       msg ? std::string(msg) : std::string(sqlite3_errmsg(db)));
    if (msg) sqlite3_free(msg);
    return false;
  }
  return true;
}

class Stmt {
 public:
  Stmt(const std::string& sql, Error& error) : db_(db_handle()) {
    if (!db_) {
      error = make_error(500, "ACC-500-001", "数据库未初始化");
      return;
    }
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt_, nullptr) != SQLITE_OK) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_));
    }
  }
  ~Stmt() {
    if (stmt_) sqlite3_finalize(stmt_);
  }
  Stmt(const Stmt&) = delete;
  Stmt& operator=(const Stmt&) = delete;

  bool ok() const { return stmt_ != nullptr; }
  int step() { return stmt_ ? sqlite3_step(stmt_) : SQLITE_ERROR; }
  void bind(int i, const std::string& v) {
    if (stmt_) {
      sqlite3_bind_text(stmt_, i, v.c_str(), static_cast<int>(v.size()),
                        SQLITE_TRANSIENT);
    }
  }
  void bind(int i, const char* v) {
    if (stmt_) sqlite3_bind_text(stmt_, i, v, -1, SQLITE_TRANSIENT);
  }
  void bind(int i, int64_t v) {
    if (stmt_) sqlite3_bind_int64(stmt_, i, v);
  }
  void bind_null(int i) {
    if (stmt_) sqlite3_bind_null(stmt_, i);
  }
  std::string text(int col) const {
    if (!stmt_) return "";
    const unsigned char* p = sqlite3_column_text(stmt_, col);
    if (!p) return "";
    return std::string(reinterpret_cast<const char*>(p),
                       static_cast<size_t>(sqlite3_column_bytes(stmt_, col)));
  }
  int64_t integer(int col) const {
    return stmt_ ? sqlite3_column_int64(stmt_, col) : 0;
  }

 private:
  sqlite3* db_ = nullptr;
  sqlite3_stmt* stmt_ = nullptr;
};

bool begin_tx(Error& error) { return exec_sql("BEGIN IMMEDIATE", error); }
bool commit_tx(Error& error) { return exec_sql("COMMIT", error); }
void rollback_tx() {
  sqlite3* db = db_handle();
  if (db) sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
}

std::string placeholders(size_t n) {
  std::string out;
  for (size_t i = 0; i < n; ++i) {
    if (i) out += ",";
    out += "?";
  }
  return out;
}

struct Param {
  bool is_text = true;
  std::string text;
  int64_t number = 0;
};
void bind_params(Stmt& st, const std::vector<Param>& params) {
  int idx = 1;
  for (const auto& p : params) {
    if (p.is_text) st.bind(idx++, p.text);
    else st.bind(idx++, p.number);
  }
}
Param text_param(const std::string& v) {
  Param p;
  p.is_text = true;
  p.text = v;
  return p;
}
Param int_param(int64_t v) {
  Param p;
  p.is_text = false;
  p.number = v;
  return p;
}

std::string lower_ext(const std::string& name) {
  auto pos = name.find_last_of('.');
  if (pos == std::string::npos) return "";
  std::string ext = name.substr(pos + 1);
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext;
}

std::string basename_safe(const std::string& name) {
  std::string base = name;
  auto slash = base.find_last_of("/\\");
  if (slash != std::string::npos) base = base.substr(slash + 1);
  std::string out;
  for (unsigned char c : base) {
    if (c < 0x20 || c == 0x7F) continue;
    out.push_back(static_cast<char>(c));
  }
  if (out.size() > 255) out.resize(255);
  return out.empty() ? "upload.bin" : out;
}

bool is_allowed_evidence_ext(const std::string& ext) {
  static const std::set<std::string> kAllowed = {
      "png",  "jpg",  "jpeg", "gif",  "webp", "bmp",  "svg",  "pdf",
      "txt",  "log",  "json", "jsonl","csv",  "md",   "html", "htm",
      "xml",  "yaml", "yml",  "zip",  "gz",   "tar",  "7z",   "mp4",
      "webm", "mp3",  "wav",  "har",  "sql",  "doc",  "docx", "xls",
      "xlsx", "ppt",  "pptx", "rtf",  "toml", "ini",  "cfg",  "patch",
      "diff", "trace", "pcap"};
  return kAllowed.count(ext) > 0;
}

Json parse_array_or_wrap(const std::string& text) {
  Json out;
  std::string err;
  if (!text.empty() && Json::parse(text, out, err) && out.is_array()) return out;
  Json arr = Json::array();
  if (!text.empty()) arr.push_back(Json(text));
  return arr;
}

Json parse_object_or_empty(const std::string& text) {
  Json out;
  std::string err;
  if (!text.empty() && Json::parse(text, out, err) && out.is_object()) return out;
  return Json::object();
}

std::string value_as_text(const Json& v) {
  if (v.is_string()) return v.as_string();
  if (v.is_null()) return "";
  if (v.is_bool()) return v.as_bool() ? "true" : "false";
  if (v.is_number()) {
    if (v.type() == Json::Type::Int) return std::to_string(v.as_int());
    std::ostringstream os;
    os << v.as_double();
    return os.str();
  }
  return v.dump();
}

bool string_list(const Json& v, std::vector<std::string>& out) {
  if (v.is_array()) {
    for (const auto& item : v.items()) {
      if (!item.is_string() || is_blank(item.as_string())) return false;
      out.push_back(item.as_string());
    }
    return !out.empty();
  }
  if (v.is_string() && !is_blank(v.as_string())) {
    out.push_back(v.as_string());
    return true;
  }
  return false;
}

Json strings_to_json(const std::vector<std::string>& list) {
  Json arr = Json::array();
  for (const auto& s : list) arr.push_back(Json(s));
  return arr;
}

Json trim_array(const Json& src, size_t n) {
  Json out = Json::array();
  for (size_t i = 0; i < n && i < src.size(); ++i) out.push_back(src.at(i));
  return out;
}

bool role_in(const Actor& actor, std::initializer_list<const char*> roles) {
  for (const char* r : roles) {
    if (actor.role == r) return true;
  }
  return false;
}

bool require_project_member(const Actor& actor, const std::string& project,
                            Error& error) {
  if (is_blank(project)) {
    error = make_error(422, "ACC-422-001", "缺少 project",
                       {"在请求体或查询串中提供 project（项目 ID，如 ENG）"});
    return false;
  }
  if (!in_project(actor, project)) {
    error = make_error(404, "ACC-404-001", "项目不存在或无权访问",
                       {"确认 token 的 projects 是否包含该 project"});
    return false;
  }
  return true;
}

std::string pick_project(const Json& query_or_body) {
  std::string p = query_or_body["project"].string_or("");
  if (p.empty()) p = query_or_body["project_id"].string_or("");
  return p;
}

bool project_list(const Actor& actor, const Json& query, std::vector<std::string>& out,
                  Error& error) {
  const std::string requested = pick_project(query);
  if (!requested.empty()) {
    if (!in_project(actor, requested)) {
      error = make_error(404, "ACC-404-001", "项目不存在或无权访问",
                         {"确认 token 的 projects 是否包含该 project"});
      return false;
    }
    out.push_back(requested);
    return true;
  }
  if (actor.projects.empty()) {
    error = make_error(403, "ACC-403-001", "当前令牌未绑定任何项目",
                       {"用 qs/admin 重新签发带 project_ids 的 token"});
    return false;
  }
  out = actor.projects;
  return true;
}

std::string cursor_encode(const std::string& created_at, const std::string& id) {
  return base64_encode(created_at + "|" + id);
}

bool cursor_decode(const std::string& cursor, std::string& created_at,
                   std::string& id, Error& error) {
  if (cursor.empty()) return true;
  std::string raw;
  if (!base64_decode(cursor, raw)) {
    error = make_error(400, "ACC-400-001", "cursor 不是合法 base64",
                       {"省略 cursor 从第一页开始"});
    return false;
  }
  auto pos = raw.rfind('|');
  if (pos == std::string::npos || pos == 0 || pos + 1 >= raw.size()) {
    error = make_error(400, "ACC-400-001", "cursor 内容非法",
                       {"cursor 应为 base64(created_at + '|' + id)"});
    return false;
  }
  created_at = raw.substr(0, pos);
  id = raw.substr(pos + 1);
  return true;
}

int64_t limit_of(const Json& query) {
  int64_t limit = query["limit"].as_int(50);
  if (limit <= 0) limit = 50;
  if (limit > 200) limit = 200;
  return limit;
}

bool string_field(const Json& body, const char* key, std::string& out,
                  bool required, Error& error, const std::string& hint) {
  const Json* v = body.find(key);
  if (!v || v->is_null()) {
    if (required) {
      error = make_error(422, "ACC-422-001", std::string("缺少字段 ") + key,
                         {hint});
      return false;
    }
    out.clear();
    return true;
  }
  if (!v->is_string()) {
    error = make_error(422, "ACC-422-001", std::string("字段 ") + key + " 必须是字符串",
                       {hint});
    return false;
  }
  out = v->as_string();
  if (required && is_blank(out)) {
    error = make_error(422, "ACC-422-001", std::string("字段 ") + key + " 不能为空",
                       {hint});
    return false;
  }
  return true;
}

std::string new_id(const std::string& prefix, int width, Error& error) {
  sqlite3* db = db_handle();
  if (!db) {
    error = make_error(500, "ACC-500-001", "数据库未初始化");
    return "";
  }
  std::string table;
  if (prefix.rfind("WO-", 0) == 0) table = "work_order";
  else if (prefix.rfind("HO-", 0) == 0) table = "handover";
  else if (prefix.rfind("TC-", 0) == 0) table = "test_case";
  else if (prefix.rfind("ENV-", 0) == 0) table = "test_env";
  else if (prefix.rfind("RUN-", 0) == 0) table = "test_run";
  else if (prefix.rfind("RV-", 0) == 0) table = "review_record";
  else {
    error = make_error(500, "ACC-500-001", "未知 ID 前缀");
    return "";
  }
  Stmt cnt("SELECT COUNT(*) FROM " + table + " WHERE id LIKE ?", error);
  if (!cnt.ok()) return "";
  cnt.bind(1, prefix + "%");
  int64_t n = 0;
  if (cnt.step() == SQLITE_ROW) n = cnt.integer(0);
  for (int attempt = 0; attempt < 1000; ++attempt) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%0*lld", width,
                  static_cast<long long>(n + 1 + attempt));
    std::string id = prefix + buf;
    Stmt exists("SELECT 1 FROM " + table + " WHERE id = ?", error);
    if (!exists.ok()) return "";
    exists.bind(1, id);
    if (exists.step() != SQLITE_ROW) return id;
  }
  error = make_error(500, "ACC-500-001", "ID 生成失败");
  return "";
}

std::string random_evidence_id(Error& error) {
  std::random_device rd;
  std::mt19937_64 rng(rd());
  for (int i = 0; i < 100; ++i) {
    uint64_t v = rng();
    char buf[32];
    std::snprintf(buf, sizeof(buf), "EV-%012llx",
                  static_cast<unsigned long long>(v & 0xFFFFFFFFFFFFull));
    Stmt st("SELECT 1 FROM evidence WHERE id = ?", error);
    if (!st.ok()) return "";
    st.bind(1, buf);
    if (st.step() != SQLITE_ROW) return buf;
  }
  error = make_error(500, "ACC-500-001", "证据 ID 生成失败");
  return "";
}

// 审计链：detail 内嵌 token_id / payload_hash，与 001 表结构兼容。
bool audit_append(const Actor& actor, const std::string& action,
                  const std::string& target, const Json& payload, Error& error) {
  int64_t seq = 0;
  {
    Stmt st("SELECT COALESCE(MAX(seq),0)+1 FROM audit_event", error);
    if (!st.ok()) return false;
    if (st.step() == SQLITE_ROW) seq = st.integer(0);
  }
  std::string prev(64, '0');
  {
    Stmt st("SELECT hash FROM audit_event ORDER BY seq DESC LIMIT 1", error);
    if (!st.ok()) return false;
    if (st.step() == SQLITE_ROW) {
      std::string h = st.text(0);
      if (h.size() == 64) prev = h;
    }
  }
  const std::string at = now_iso(error);
  if (at.empty()) return false;

  Json detail = Json::object();
  detail.set("token_id", Json(actor.token_id));
  detail.set("payload_hash", Json(ahsha::sha256Hex(payload.dump())));
  detail.set("payload", payload);
  const std::string detail_text = detail.dump();

  // 与 scripts/verify-audit.py 的 canonical 完全一致：
  // 键按字典序、无空格、UTF-8 原样（ensure_ascii=False）。
  Json canonical = Json::object();
  canonical.set("action", Json(action));
  canonical.set("actor", Json(actor.user_id));
  canonical.set("at", Json(at));
  canonical.set("detail", Json(detail_text));
  canonical.set("prev_hash", Json(prev));
  canonical.set("role", Json(actor.role));
  canonical.set("seq", Json(seq));
  canonical.set("server_at", Json(at));
  canonical.set("target", Json(target));
  const std::string hash = ahsha::sha256Hex(canonical.dump());

  Stmt ins(
      "INSERT INTO audit_event(seq,prev_hash,hash,at,actor,role,action,target,detail,server_at) "
      "VALUES(?,?,?,?,?,?,?,?,?,?)",
      error);
  if (!ins.ok()) return false;
  ins.bind(1, seq);
  ins.bind(2, prev);
  ins.bind(3, hash);
  ins.bind(4, at);
  ins.bind(5, actor.user_id);
  ins.bind(6, actor.role);
  ins.bind(7, action);
  ins.bind(8, target);
  ins.bind(9, detail_text);
  ins.bind(10, at);
  if (ins.step() != SQLITE_DONE) {
    error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
    return false;
  }
  return true;
}

// ================================================================== 证据文件
fs::path data_dir() {
  const char* env = std::getenv("AH_DATA_DIR");
  if (env && *env) return fs::path(env);
  return fs::path("data");
}

fs::path blob_path(const std::string& sha) {
  return data_dir() / "blobs" / sha.substr(0, 2) / sha;
}

bool read_file(const fs::path& path, std::string& out, Error& error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = make_error(404, "ACC-404-001", "证据文件不存在",
                       {"重新上传该证据（blob 可能已被清理）"});
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

bool write_blob(const std::string& sha, const std::string& content, bool& created,
                Error& error) {
  created = false;
  const fs::path path = blob_path(sha);
  std::error_code ec;
  if (fs::exists(path, ec)) {
    auto size = fs::file_size(path, ec);
    if (!ec && size == content.size()) return true;
  }
  fs::create_directories(path.parent_path(), ec);
  if (ec) {
    error = make_error(500, "ACC-500-001", "创建证据目录失败：" + ec.message());
    return false;
  }
  const fs::path tmp = path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      error = make_error(500, "ACC-500-001", "写入证据临时文件失败");
      return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!out) {
      error = make_error(500, "ACC-500-001", "写入证据文件失败");
      return false;
    }
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    std::error_code ec2;
    if (fs::exists(path, ec2) && fs::file_size(path, ec2) == content.size()) {
      fs::remove(tmp, ec2);
      return true;
    }
    std::error_code rmec;
    fs::remove(tmp, rmec);
    error = make_error(500, "ACC-500-001", "落盘证据失败：" + ec.message());
    return false;
  }
  created = true;
  return true;
}

void remove_blob_if_created(const std::string& sha, bool created) {
  if (!created) return;
  std::error_code ec;
  fs::remove(blob_path(sha), ec);
}

struct EvidenceRow {
  std::string id;
  std::string sha256;
  int64_t bytes = 0;
  std::string mime;
  std::string orig_name;
  std::string project;
  std::string candidate;
  std::string role;
  std::string sensitivity;
  std::string at;
};

bool fetch_evidence(const Actor& actor, const std::string& id, EvidenceRow& row,
                    Error& error) {
  if (actor.projects.empty()) {
    error = make_error(404, "ACC-404-001", "证据不存在",
                       {"确认证据 ID 与 token 的项目范围"});
    return false;
  }
  std::string sql =
      "SELECT id,sha256,bytes,mime,orig_name,origin_project,"
      "COALESCE(candidate_id,''),role,sensitivity,server_at "
      "FROM evidence WHERE id = ? AND origin_project IN (" +
      placeholders(actor.projects.size()) + ")";
  Stmt st(sql, error);
  if (!st.ok()) return false;
  int idx = 1;
  st.bind(idx++, id);
  for (const auto& p : actor.projects) st.bind(idx++, p);
  if (st.step() != SQLITE_ROW) {
    error = make_error(404, "ACC-404-001", "证据不存在",
                       {"确认证据 ID 与 token 的项目范围"});
    return false;
  }
  row.id = st.text(0);
  row.sha256 = st.text(1);
  row.bytes = st.integer(2);
  row.mime = st.text(3);
  row.orig_name = st.text(4);
  row.project = st.text(5);
  row.candidate = st.text(6);
  row.role = st.text(7);
  row.sensitivity = st.text(8);
  row.at = st.text(9);
  return true;
}

std::string evidence_target(const std::string& evidence_id) {
  Error ignored;
  Stmt st(
      "SELECT detail FROM audit_event WHERE action='evidence.uploaded' AND target=? "
      "ORDER BY seq DESC LIMIT 1",
      ignored);
  if (!st.ok()) return "";
  st.bind(1, evidence_id);
  if (st.step() != SQLITE_ROW) return "";
  Json detail;
  std::string err;
  if (!Json::parse(st.text(0), detail, err)) return "";
  return detail["payload"]["target"].as_string();
}

// ================================================================== 行序列化
Json order_from_stmt(const Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("title", Json(st.text(2)));
  o.set("severity", Json(st.text(3)));
  o.set("module", Json(st.text(4)));
  o.set("assignee_role", Json(st.text(5)));
  o.set("status", Json(st.text(6)));
  o.set("blocking", Json(st.integer(7) != 0));
  o.set("reproduce", parse_array_or_wrap(st.text(8)));
  o.set("actual", Json(st.text(9)));
  o.set("expected", Json(st.text(10)));
  o.set("acceptance", parse_array_or_wrap(st.text(11)));
  o.set("evidence_required", parse_array_or_wrap(st.text(12)));
  o.set("ack_by", Json(st.text(13)));
  o.set("ack_at", Json(st.text(14)));
  o.set("created_at", Json(st.text(15)));
  return o;
}

const char* kOrderSelect =
    "SELECT id,project_id,title,severity,module,assignee_role,status,blocking,"
    "reproduce_json,actual,expected,acceptance_json,evidence_required_json,"
    "ack_by,ack_at,created_at FROM work_order";

struct OrderRow {
  std::string id;
  std::string project;
  std::string status;
};

bool fetch_order(const Actor& actor, const std::string& id, OrderRow& row,
                 Error& error) {
  if (actor.projects.empty()) {
    error = make_error(404, "ACC-404-001", "工单不存在",
                       {"确认工单 ID 与 token 项目范围"});
    return false;
  }
  std::string sql = std::string(kOrderSelect) + " WHERE id = ? AND project_id IN (" +
                    placeholders(actor.projects.size()) + ")";
  Stmt st(sql, error);
  if (!st.ok()) return false;
  int idx = 1;
  st.bind(idx++, id);
  for (const auto& p : actor.projects) st.bind(idx++, p);
  if (st.step() != SQLITE_ROW) {
    error = make_error(404, "ACC-404-001", "工单不存在",
                       {"确认工单 ID 与 token 项目范围"});
    return false;
  }
  row.id = st.text(0);
  row.project = st.text(1);
  row.status = st.text(6);
  return true;
}

Json handover_from_stmt(const Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("candidate", Json(st.text(2)));
  o.set("candidate_id", Json(st.text(2)));
  o.set("sha256", Json(st.text(3)));
  o.set("to", parse_array_or_wrap(st.text(4)));
  o.set("artifacts", Json(st.text(5)));
  o.set("env", Json(st.text(6)));
  o.set("accounts", Json(st.text(7)));
  o.set("known_issues", Json(st.text(8)));
  o.set("untestable", Json(st.text(9)));
  o.set("contact", Json(st.text(10)));
  o.set("from_user", Json(st.text(11)));
  o.set("at", Json(st.text(12)));
  o.set("ack_by", Json(st.text(13)));
  o.set("ack_at", Json(st.text(14)));
  return o;
}

const char* kHandoverSelect =
    "SELECT id,project_id,candidate_id,sha256,to_json,artifacts,env,accounts,"
    "known_issues,untestable,contact,from_user,at,ack_by,ack_at FROM handover";

Json case_from_stmt(const Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("name", Json(st.text(2)));
  o.set("target", Json(st.text(3)));
  o.set("type", Json(st.text(4)));
  o.set("steps", Json(st.text(5)));
  o.set("expect", Json(st.text(6)));
  o.set("candidate", Json(st.text(7)));
  o.set("candidate_id", Json(st.text(7)));
  o.set("at", Json(st.text(8)));
  return o;
}

const char* kCaseSelect =
    "SELECT id,project_id,name,target,type,steps,expect,COALESCE(candidate_id,''),at "
    "FROM test_case";

Json env_from_stmt(const Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("name", Json(st.text(2)));
  o.set("os", Json(st.text(3)));
  o.set("browser", Json(st.text(4)));
  o.set("build", Json(st.text(5)));
  o.set("account", Json(st.text(6)));
  o.set("at", Json(st.text(7)));
  return o;
}

const char* kEnvSelect =
    "SELECT id,project_id,name,os,browser,build,account,at FROM test_env";

Json run_from_stmt(const Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("candidate", Json(st.text(2)));
  o.set("candidate_id", Json(st.text(2)));
  o.set("executor", Json(st.text(3)));
  o.set("env", Json(st.text(4)));
  o.set("case_ids", parse_array_or_wrap(st.text(5)));
  o.set("evidence_ids", parse_array_or_wrap(st.text(6)));
  o.set("passed", Json(st.integer(7)));
  o.set("failed", Json(st.integer(8)));
  o.set("blocked", Json(st.integer(9)));
  o.set("note", Json(st.text(10)));
  o.set("at", Json(st.text(11)));
  return o;
}

const char* kRunSelect =
    "SELECT id,project_id,COALESCE(candidate_id,''),executor,env,case_ids_json,"
    "evidence_ids_json,passed,failed,blocked,note,at FROM test_run";

Json review_from_stmt(const Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("subject", Json(st.text(2)));
  o.set("author", Json(st.text(3)));
  o.set("reviewer", Json(st.text(4)));
  o.set("method", Json(st.text(5)));
  o.set("evidence", Json(st.text(6)));
  o.set("verdict", Json(st.text(7)));
  o.set("at", Json(st.text(8)));
  return o;
}

const char* kReviewSelect =
    "SELECT id,project_id,subject,author,reviewer,method,evidence,verdict,at "
    "FROM review_record";

bool fetch_candidate_ok(const std::string& project, const std::string& candidate,
                        Error& error) {
  if (candidate.empty()) return true;
  Stmt st("SELECT 1 FROM candidate WHERE id=? AND project_id=?", error);
  if (!st.ok()) return false;
  st.bind(1, candidate);
  st.bind(2, project);
  if (st.step() != SQLITE_ROW) {
    error = make_error(422, "ACC-422-001", "candidate 不存在或不属于该项目",
                       {"先登记候选，或改用已有候选 ID"});
    return false;
  }
  return true;
}

}  // namespace

// ================================================================== 公共小工具
Error make_error(int status, std::string code, std::string message,
                 std::vector<std::string> fixes) {
  Error e;
  e.status = status;
  e.code = std::move(code);
  e.message = std::move(message);
  e.fixes = std::move(fixes);
  return e;
}

bool in_project(const Actor& actor, const std::string& project_id) {
  if (project_id.empty()) return false;
  for (const auto& p : actor.projects) {
    if (p == project_id) return true;
  }
  return false;
}

int auth_status(const std::string& code) {
  if (code.rfind("ACC-5", 0) == 0) return 500;
  if (code == "ACC-403-001") return 403;
  return 401;
}

bool is_hex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (unsigned char c : s) {
    if (!std::isxdigit(c)) return false;
  }
  return true;
}

bool is_blank(const std::string& s) {
  for (unsigned char c : s) {
    if (!std::isspace(c)) return false;
  }
  return true;
}

std::string trim_copy(const std::string& s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string to_lower_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool parse_int64(const std::string& s, int64_t& out) {
  if (s.empty()) return false;
  try {
    size_t pos = 0;
    long long v = std::stoll(s, &pos);
    if (pos != s.size()) return false;
    out = static_cast<int64_t>(v);
    return true;
  } catch (...) {
    return false;
  }
}

std::string base64_encode(const std::string& raw) {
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

bool base64_decode(const std::string& text, std::string& raw) {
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

// ================================================================== Json 方法
std::string Json::dump() const {
  std::string out;
  switch (type_) {
    case Type::Null:
      out = "null";
      break;
    case Type::Bool:
      out = bool_ ? "true" : "false";
      break;
    case Type::Int:
      out = std::to_string(int_);
      break;
    case Type::Real: {
      char buf[64];
      std::snprintf(buf, sizeof(buf), "%.17g", real_);
      out = buf;
      break;
    }
    case Type::String:
      dump_string(out, str_);
      break;
    case Type::Array: {
      out.push_back('[');
      for (size_t i = 0; i < arr_.size(); ++i) {
        if (i) out.push_back(',');
        out += arr_[i].dump();
      }
      out.push_back(']');
      break;
    }
    case Type::Object: {
      out.push_back('{');
      for (size_t i = 0; i < obj_.size(); ++i) {
        if (i) out.push_back(',');
        dump_string(out, obj_[i].first);
        out.push_back(':');
        out += obj_[i].second.dump();
      }
      out.push_back('}');
      break;
    }
  }
  return out;
}

bool Json::parse(const std::string& text, Json& out, std::string& error,
                 size_t max_depth) {
  JsonParser parser(text, max_depth);
  return parser.parse(out, error);
}

// ================================================================== 工单
Store& Store::get() {
  static Store instance;
  return instance;
}

bool Store::list_orders(const Actor& actor, const Json& query, Json& data,
                        Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  std::vector<std::string> projects;
  if (!project_list(actor, query, projects, error)) return false;

  std::string sql = std::string(kOrderSelect) + " WHERE project_id IN (" +
                    placeholders(projects.size()) + ")";
  std::vector<Param> params;
  for (const auto& p : projects) params.push_back(text_param(p));

  const std::string status = query["status"].as_string();
  if (!status.empty()) {
    static const std::set<std::string> kStatuses = {"open", "acked", "submitted",
                                                    "verified", "rejected"};
    if (!kStatuses.count(status)) {
      error = make_error(422, "ACC-422-001", "status 非法",
                         {"status 只能是 open/acked/submitted/verified/rejected"});
      return false;
    }
    sql += " AND status = ?";
    params.push_back(text_param(status));
  }

  const std::string assignee = query["assignee"].as_string();
  if (!assignee.empty()) {
    std::string role = assignee;
    if (assignee == "me") {
      role = actor.role;
    } else if (assignee != "dev" && assignee != "wb" && assignee != "bb" &&
               assignee != "qs" && assignee != "admin" && assignee != "client") {
      Stmt st("SELECT role FROM app_user WHERE id = ?", error);
      if (!st.ok()) return false;
      st.bind(1, assignee);
      if (st.step() != SQLITE_ROW) {
        error = make_error(404, "ACC-404-001", "assignee 不存在",
                           {"assignee 传 me、角色名或有效用户 ID"});
        return false;
      }
      role = st.text(0);
    }
    sql += " AND assignee_role = ?";
    params.push_back(text_param(role));
  }

  std::string created_at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), created_at, last_id, error)) {
    return false;
  }
  if (!created_at.empty()) {
    sql += " AND (created_at < ? OR (created_at = ? AND id < ?))";
    params.push_back(text_param(created_at));
    params.push_back(text_param(created_at));
    params.push_back(text_param(last_id));
  }

  const int64_t limit = limit_of(query);
  sql += " ORDER BY created_at DESC, id DESC LIMIT ?";
  params.push_back(int_param(limit + 1));

  Stmt st(sql, error);
  if (!st.ok()) return false;
  bind_params(st, params);
  Json items = Json::array();
  while (st.step() == SQLITE_ROW) items.push_back(order_from_stmt(st));
  const bool has_more = static_cast<int64_t>(items.size()) > limit;
  std::string next;
  if (has_more) {
    items = trim_array(items, static_cast<size_t>(limit));
    const Json& last = items.at(items.size() - 1);
    next = cursor_encode(last["created_at"].as_string(), last["id"].as_string());
  }
  data = Json::object();
  data.set("items", std::move(items));
  data.set("next_cursor", Json(next));
  return true;
}

bool Store::get_order(const Actor& actor, const std::string& id, Json& data,
                      Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  OrderRow row;
  if (!fetch_order(actor, id, row, error)) return false;

  Json order = Json::object();
  {
    std::string sql = std::string(kOrderSelect) + " WHERE id = ? AND project_id IN (" +
                      placeholders(actor.projects.size()) + ")";
    Stmt st(sql, error);
    if (!st.ok()) return false;
    int idx = 1;
    st.bind(idx++, id);
    for (const auto& p : actor.projects) st.bind(idx++, p);
    if (st.step() != SQLITE_ROW) {
      error = make_error(404, "ACC-404-001", "工单不存在", {"确认工单 ID"});
      return false;
    }
    order = order_from_stmt(st);
  }

  Json events = Json::array();
  Json submits = Json::array();
  Json verifies = Json::array();
  Stmt st(
      "SELECT id,seq,action,by_user,at,payload_json FROM order_event "
      "WHERE order_id = ? ORDER BY seq ASC",
      error);
  if (!st.ok()) return false;
  st.bind(1, id);
  while (st.step() == SQLITE_ROW) {
    Json ev = Json::object();
    ev.set("id", Json(st.text(0)));
    ev.set("seq", Json(st.integer(1)));
    const std::string action = st.text(2);
    ev.set("action", Json(action));
    ev.set("by", Json(st.text(3)));
    ev.set("by_user", Json(st.text(3)));
    ev.set("at", Json(st.text(4)));
    Json payload = parse_object_or_empty(st.text(5));
    ev.set("payload", payload);
    events.push_back(ev);
    if (action == "submit") {
      Json s = payload;
      s.set("at", Json(st.text(4)));
      s.set("by", Json(st.text(3)));
      submits.push_back(std::move(s));
    } else if (action == "verify") {
      Json v = payload;
      v.set("at", Json(st.text(4)));
      v.set("by", Json(st.text(3)));
      verifies.push_back(std::move(v));
    }
  }
  data = order;
  data.set("events", std::move(events));
  data.set("submits", std::move(submits));
  data.set("verifies", std::move(verifies));
  return true;
}

bool Store::create_order(const Actor& actor, const Json& body, Json& data,
                         Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (!role_in(actor, {"qs", "admin"})) {
    error = make_error(403, "ACC-403-001", "仅 qs/admin 可新建工单",
                       {"用 qs/admin 令牌调用"});
    return false;
  }
  const std::string project = pick_project(body);
  if (!require_project_member(actor, project, error)) return false;

  std::string title;
  if (!string_field(body, "title", title, true, error,
                    "提供 title（一句话描述问题）")) {
    return false;
  }
  const std::string severity = body["severity"].string_or("P2");
  if (severity != "P0" && severity != "P1" && severity != "P2" &&
      severity != "P3") {
    error = make_error(422, "ACC-422-001", "severity 非法",
                       {"severity 只能是 P0/P1/P2/P3"});
    return false;
  }
  const std::string module = body["module"].string_or("");
  const std::string assignee_role = body["assignee_role"].string_or("dev");
  if (assignee_role != "dev" && assignee_role != "wb" &&
      assignee_role != "bb" && assignee_role != "qs" &&
      assignee_role != "admin") {
    error = make_error(422, "ACC-422-001", "assignee_role 非法",
                       {"assignee_role 只能是 dev/wb/bb/qs/admin"});
    return false;
  }
  const std::string actual = body["actual"].string_or("");
  const std::string expected = body["expected"].string_or("");

  auto array_or_single = [](const Json& v, const char* key, Error& err,
                            Json& out) -> bool {
    if (v.is_null()) {
      out = Json::array();
      return true;
    }
    if (v.is_array() && v.size() == 0) {
      out = Json::array();
      return true;
    }
    std::vector<std::string> list;
    if (!string_list(v, list)) {
      err = make_error(422, "ACC-422-001",
                       std::string(key) + " 必须是非空字符串数组",
                       {std::string("把 ") + key + " 改成 [\"...\"]，或省略该字段"});
      return false;
    }
    out = strings_to_json(list);
    return true;
  };

  Json reproduce = Json::array();
  Json acceptance = Json::array();
  Json evidence_required = Json::array();
  if (!array_or_single(body["reproduce"], "reproduce", error, reproduce)) return false;
  if (!array_or_single(body["acceptance"], "acceptance", error, acceptance)) {
    return false;
  }
  if (!array_or_single(body["evidence_required"], "evidence_required", error,
                       evidence_required)) {
    return false;
  }

  std::string id = body["id"].string_or("");
  if (id.empty()) {
    id = new_id("WO-" + project + "-", 4, error);
    if (id.empty()) return false;
  } else {
    static const std::regex kIdRe(R"(^[A-Za-z0-9._-]{1,64}$)");
    if (!std::regex_match(id, kIdRe)) {
      error = make_error(422, "ACC-422-001", "id 非法",
                         {"id 只能包含字母/数字/._-，长度 1..64"});
      return false;
    }
  }

  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO work_order(id,project_id,title,severity,module,assignee_role,"
        "status,blocking,reproduce_json,actual,expected,acceptance_json,"
        "evidence_required_json,ack_by,ack_at,created_at) "
        "VALUES(?,?,?,?,?,?,'open',?,?,?,?,?,?,'','',?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, project);
    ins.bind(3, title);
    ins.bind(4, severity);
    ins.bind(5, module);
    ins.bind(6, assignee_role);
    ins.bind(7, body["blocking"].as_bool(false) ? 1 : 0);
    ins.bind(8, reproduce.dump());
    ins.bind(9, actual);
    ins.bind(10, expected);
    ins.bind(11, acceptance.dump());
    ins.bind(12, evidence_required.dump());
    ins.bind(13, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(409, "ACC-409-001", "工单 ID 已存在",
                         {"换一个 id，或省略 id 让服务端生成"});
      rollback_tx();
      return false;
    }
  }
  Json payload = body;
  payload.set("id", Json(id));
  payload.set("project", Json(project));
  if (!audit_append(actor, "order.created", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  return get_order(actor, id, data, error);
}

bool Store::order_action(const Actor& actor, const std::string& id,
                         const std::string& action, const Json& body, Json& data,
                         Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (action != "ack" && action != "submit" && action != "verify" &&
      action != "reopen") {
    error = make_error(404, "ACC-404-001", "未知工单动作",
                       {"动作只能是 ack/submit/verify/reopen"});
    return false;
  }
  if (action == "verify" || action == "reopen") {
    if (!role_in(actor, {"qs", "admin"})) {
      error = make_error(403, "ACC-403-001", "仅 qs/admin 可 verify/reopen",
                         {"dev/bb/wb 只能 ack/submit；复核请交 qs/admin"});
      return false;
    }
  } else if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能修改工单",
                       {"用 dev/wb/bb/qs/admin 令牌操作"});
    return false;
  }

  OrderRow row;
  if (!fetch_order(actor, id, row, error)) return false;

  if (action == "ack" && row.status != "open") {
    error = make_error(409, "ACC-409-001", "状态非法转移：ack 只允许 open→acked",
                       {"先 GET /orders/" + id + " 确认当前 status=" + row.status});
    return false;
  }
  if (action == "submit" && row.status != "acked") {
    error = make_error(409, "ACC-409-001",
                       "状态非法转移：submit 只允许 acked→submitted",
                       {"先 POST /orders/" + id + "/ack 承接工单"});
    return false;
  }
  if (action == "verify" && row.status != "submitted") {
    error = make_error(409, "ACC-409-001",
                       "状态非法转移：verify 只允许 submitted→verified/rejected",
                       {"当前 status=" + row.status + "；等待提交后再复核"});
    return false;
  }
  if (action == "reopen" && row.status != "rejected") {
    error = make_error(409, "ACC-409-001",
                       "状态非法转移：reopen 只允许 rejected→open",
                       {"只有被退回（rejected）的工单可以重新打开"});
    return false;
  }

  Json payload = Json::object();
  if (action == "submit") {
    std::vector<std::string> fixes;
    for (const char* key : {"before", "after", "command", "evidence_sha"}) {
      const Json* v = body.find(key);
      if (!v || !v->is_string() || is_blank(v->as_string())) {
        fixes.push_back(std::string("补充 ") + key +
                        (std::string(key) == "before"
                             ? "（修复前响应/截图说明）"
                             : std::string(key) == "after"
                                   ? "（修复后响应/截图说明）"
                                   : std::string(key) == "command"
                                         ? "（可复跑的命令）"
                                         : "（64 位 hex 证据哈希）"));
      }
    }
    if (!fixes.empty()) {
      error = make_error(422, "ACC-422-001", "submit 四个字段缺一或为空", fixes);
      return false;
    }
    const std::string evidence_sha =
        to_lower_ascii(trim_copy(body["evidence_sha"].as_string()));
    if (!is_hex64(evidence_sha)) {
      error = make_error(422, "ACC-422-002", "evidence_sha 必须是 64 位十六进制",
                         {"用 GET /api/v1/evidence/{id} 的 sha256（64 hex）"});
      return false;
    }
    std::string evidence_id;
    {
      Stmt st("SELECT id,origin_project FROM evidence WHERE sha256 = ?", error);
      if (!st.ok()) return false;
      st.bind(1, evidence_sha);
      if (st.step() != SQLITE_ROW) {
        error = make_error(422, "ACC-422-002",
                           "evidence_sha 在证据库中不存在（疑似伪造）",
                           {"先 POST /api/v1/evidence/upload，再用返回的 sha256 提交"});
        return false;
      }
      evidence_id = st.text(0);
      if (st.text(1) != row.project) {
        error = make_error(422, "ACC-422-002", "evidence_sha 不属于该工单项目",
                           {"改用同项目证据；跨项目证据不能作为工单凭证"});
        return false;
      }
      // 证据必须锚定到本工单：否则可以拿 A 工单的证据给 B 工单交差（红队 A5）
      const std::string ev_target = evidence_target(evidence_id);
      if (ev_target.empty()) {
        error = make_error(
            422, "ACC-422-004",
            "该证据没有绑定工单（target 为空），不能作为工单凭证",
            {"重新上传证据，target 填本工单 ID：" + row.id,
             "未绑定对象的证据只能用于项目级说明，不能支撑单条工单的结论"});
        return false;
      }
      if (ev_target != row.id) {
        error = make_error(
            422, "ACC-422-003",
            "该证据锚定的对象不是本工单：" + ev_target + "（本工单 " + row.id + "）",
            {"重新上传证据，target 填本工单 ID：" + row.id,
             "跨工单复用证据会破坏追溯链，系统不允许",
             "如果证据确实同时支撑多个对象，请分别上传（内容相同但 target 不同）"});
        return false;
      }
    }
    payload.set("before", Json(body["before"].as_string()));
    payload.set("after", Json(body["after"].as_string()));
    payload.set("command", Json(body["command"].as_string()));
    payload.set("evidence_sha", Json(evidence_sha));
    payload.set("evidence_id", Json(evidence_id));
    payload.set("note", Json(body["note"].string_or("")));
  } else if (action == "ack") {
    payload.set("by", Json(actor.user_id));
    payload.set("client_by", Json(body["by"].string_or("")));
  } else if (action == "verify") {
    const std::string result = body["result"].string_or("");
    if (result != "verified" && result != "rejected") {
      error = make_error(422, "ACC-422-001", "result 必须是 verified 或 rejected",
                         {"result=verified 表示通过；result=rejected 表示退回"});
      return false;
    }
    payload.set("result", Json(result));
    payload.set("note", Json(body["note"].string_or("")));
  } else {
    payload.set("note", Json(body["note"].string_or("")));
  }

  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }

  {
    Stmt st("SELECT status FROM work_order WHERE id = ? AND project_id = ?", error);
    if (!st.ok()) {
      rollback_tx();
      return false;
    }
    st.bind(1, id);
    st.bind(2, row.project);
    if (st.step() != SQLITE_ROW) {
      error = make_error(404, "ACC-404-001", "工单不存在", {"确认工单 ID"});
      rollback_tx();
      return false;
    }
    if (st.text(0) != row.status) {
      error = make_error(409, "ACC-409-001", "工单状态已被其他请求改变",
                         {"重新 GET /orders/" + id + " 后重试"});
      rollback_tx();
      return false;
    }
  }

  {
    std::string sql;
    if (action == "ack") {
      sql = "UPDATE work_order SET status='acked',ack_by=?,ack_at=? "
            "WHERE id=? AND status='open'";
    } else if (action == "submit") {
      sql = "UPDATE work_order SET status='submitted' WHERE id=? AND status='acked'";
    } else if (action == "verify") {
      sql = "UPDATE work_order SET status=? WHERE id=? AND status='submitted'";
    } else {
      sql = "UPDATE work_order SET status='open',ack_by='',ack_at='' "
            "WHERE id=? AND status='rejected'";
    }
    Stmt up(sql, error);
    if (!up.ok()) {
      rollback_tx();
      return false;
    }
    int idx = 1;
    if (action == "ack") {
      up.bind(idx++, actor.user_id);
      up.bind(idx++, at);
      up.bind(idx++, id);
    } else if (action == "verify") {
      up.bind(idx++, payload["result"].as_string());
      up.bind(idx++, id);
    } else {
      up.bind(idx++, id);
    }
    if (up.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
    if (sqlite3_changes(db_handle()) != 1) {
      error = make_error(409, "ACC-409-001", "状态非法转移",
                         {"重新 GET /orders/" + id + " 确认 status"});
      rollback_tx();
      return false;
    }
  }

  int64_t seq = 1;
  {
    Stmt st("SELECT COALESCE(MAX(seq),0)+1 FROM order_event WHERE order_id=?", error);
    if (!st.ok()) {
      rollback_tx();
      return false;
    }
    st.bind(1, id);
    if (st.step() == SQLITE_ROW) seq = st.integer(0);
  }
  {
    Stmt ins(
        "INSERT INTO order_event(id,order_id,seq,action,by_user,at,payload_json) "
        "VALUES(?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, "OE-" + id + "-" + std::to_string(seq));
    ins.bind(2, id);
    ins.bind(3, seq);
    ins.bind(4, action);
    ins.bind(5, actor.user_id);
    ins.bind(6, at);
    ins.bind(7, payload.dump());
    if (ins.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
  }

  std::string audit_action = "order." + action;
  if (action == "ack") audit_action = "order.acked";
  else if (action == "submit") audit_action = "order.submitted";
  else if (action == "verify") {
    audit_action = payload["result"].as_string() == "verified" ? "order.verified"
                                                                : "order.rejected";
  } else {
    audit_action = "order.reopened";
  }
  if (!audit_append(actor, audit_action, id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  return get_order(actor, id, data, error);
}

// ================================================================== 交接单
bool Store::list_handovers(const Actor& actor, const Json& query, Json& data,
                           Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  std::vector<std::string> projects;
  if (!project_list(actor, query, projects, error)) return false;
  std::string sql = std::string(kHandoverSelect) + " WHERE project_id IN (" +
                    placeholders(projects.size()) + ")";
  std::vector<Param> params;
  for (const auto& p : projects) params.push_back(text_param(p));
  std::string at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) return false;
  if (!at.empty()) {
    sql += " AND (at < ? OR (at = ? AND id < ?))";
    params.push_back(text_param(at));
    params.push_back(text_param(at));
    params.push_back(text_param(last_id));
  }
  const int64_t limit = limit_of(query);
  sql += " ORDER BY at DESC, id DESC LIMIT ?";
  params.push_back(int_param(limit + 1));
  Stmt st(sql, error);
  if (!st.ok()) return false;
  bind_params(st, params);
  Json items = Json::array();
  while (st.step() == SQLITE_ROW) items.push_back(handover_from_stmt(st));
  const bool has_more = static_cast<int64_t>(items.size()) > limit;
  std::string next;
  if (has_more) {
    items = trim_array(items, static_cast<size_t>(limit));
    const Json& last = items.at(items.size() - 1);
    next = cursor_encode(last["at"].as_string(), last["id"].as_string());
  }
  data = Json::object();
  data.set("items", std::move(items));
  data.set("next_cursor", Json(next));
  return true;
}

bool Store::create_handover(const Actor& actor, const Json& body, Json& data,
                            Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (!role_in(actor, {"dev", "admin"})) {
    error = make_error(403, "ACC-403-001", "仅 dev/admin 可创建交接单",
                       {"交接单由开发方（dev）发起"});
    return false;
  }
  const std::string project = pick_project(body);
  if (!require_project_member(actor, project, error)) return false;

  const std::string candidate = body["candidate"].string_or(
      body["candidate_id"].as_string());
  if (is_blank(candidate)) {
    error = make_error(422, "ACC-422-001", "缺少 candidate",
                       {"提供 candidate（候选版本 ID，如 C-ENG-101）"});
    return false;
  }
  if (!fetch_candidate_ok(project, candidate, error)) return false;

  const std::string sha = to_lower_ascii(
      trim_copy(body["sha"].string_or(body["sha256"].as_string())));
  if (!is_hex64(sha)) {
    error = make_error(422, "ACC-422-002", "sha 必须是 64 位十六进制",
                       {"填候选构建产物的 SHA256（64 hex）"});
    return false;
  }

  std::vector<std::string> to;
  if (!string_list(body["to"], to)) {
    error = make_error(422, "ACC-422-001", "to 必须是非空数组",
                       {"to 填接收方列表，如 [\"bb\",\"wb\"]"});
    return false;
  }
  const std::string artifacts = value_as_text(body["artifacts"]);
  const std::string env = value_as_text(body["env"]);
  if (is_blank(artifacts)) {
    error = make_error(422, "ACC-422-001", "artifacts 不能为空",
                       {"artifacts 填产物清单/路径（交接单要求）"});
    return false;
  }
  if (is_blank(env)) {
    error = make_error(422, "ACC-422-001", "env 不能为空",
                       {"env 填环境指纹（OS/浏览器/构建号）"});
    return false;
  }

  const std::string id = new_id("HO-" + project + "-", 4, error);
  if (id.empty()) return false;
  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO handover(id,project_id,candidate_id,sha256,to_json,artifacts,"
        "env,accounts,known_issues,untestable,contact,from_user,at,ack_by,ack_at) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,'','')",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, project);
    ins.bind(3, candidate);
    ins.bind(4, sha);
    ins.bind(5, strings_to_json(to).dump());
    ins.bind(6, artifacts);
    ins.bind(7, env);
    ins.bind(8, value_as_text(body["accounts"]));
    ins.bind(9, value_as_text(body["known_issues"]));
    ins.bind(10, value_as_text(body["untestable"]));
    ins.bind(11, value_as_text(body["contact"]));
    ins.bind(12, actor.user_id);
    ins.bind(13, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
  }
  Json payload = body;
  payload.set("id", Json(id));
  payload.set("project", Json(project));
  if (!audit_append(actor, "handover.created", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("id", Json(id));
  data.set("project", Json(project));
  data.set("candidate", Json(candidate));
  data.set("sha256", Json(sha));
  data.set("to", strings_to_json(to));
  data.set("artifacts", Json(artifacts));
  data.set("env", Json(env));
  data.set("from_user", Json(actor.user_id));
  data.set("at", Json(at));
  data.set("ack_by", Json(""));
  data.set("ack_at", Json(""));
  return true;
}

bool Store::ack_handover(const Actor& actor, const std::string& id, const Json& body,
                         Json& data, Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (!role_in(actor, {"wb", "bb", "admin"})) {
    error = make_error(403, "ACC-403-001", "仅 wb/bb（黑盒/白盒）可确认接收交接单",
                       {"用 wb 或 bb 令牌 ack；dev 不能替接收方确认"});
    return false;
  }
  if (actor.projects.empty()) {
    error = make_error(404, "ACC-404-001", "交接单不存在", {"确认 ID 与项目范围"});
    return false;
  }
  std::string project;
  std::string ack_by;
  {
    std::string sql =
        "SELECT project_id,ack_by FROM handover WHERE id=? AND project_id IN (" +
        placeholders(actor.projects.size()) + ")";
    Stmt st(sql, error);
    if (!st.ok()) return false;
    int idx = 1;
    st.bind(idx++, id);
    for (const auto& p : actor.projects) st.bind(idx++, p);
    if (st.step() != SQLITE_ROW) {
      error = make_error(404, "ACC-404-001", "交接单不存在",
                         {"确认交接单 ID 与项目范围"});
      return false;
    }
    project = st.text(0);
    ack_by = st.text(1);
  }
  if (!ack_by.empty()) {
    error = make_error(409, "ACC-409-001", "交接单已被确认接收",
                       {"GET /api/v1/handovers?project=" + project +
                        " 查看 ack_by/ack_at"});
    return false;
  }

  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt up(
        "UPDATE handover SET ack_by=?,ack_at=? WHERE id=? AND project_id=? AND ack_by=''",
        error);
    if (!up.ok()) {
      rollback_tx();
      return false;
    }
    up.bind(1, actor.user_id);
    up.bind(2, at);
    up.bind(3, id);
    up.bind(4, project);
    if (up.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
    if (sqlite3_changes(db_handle()) != 1) {
      error = make_error(409, "ACC-409-001", "交接单已被确认接收",
                         {"重新 GET 交接单列表查看 ack_by"});
      rollback_tx();
      return false;
    }
  }
  Json payload = Json::object();
  payload.set("by", Json(actor.user_id));
  payload.set("client_by", Json(body["by"].string_or("")));
  if (!audit_append(actor, "handover.acked", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("id", Json(id));
  data.set("project", Json(project));
  data.set("ack_by", Json(actor.user_id));
  data.set("ack_at", Json(at));
  return true;
}

// ================================================================== 测试用例
bool Store::list_cases(const Actor& actor, const Json& query, Json& data,
                       Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  std::vector<std::string> projects;
  if (!project_list(actor, query, projects, error)) return false;
  std::string sql = std::string(kCaseSelect) + " WHERE project_id IN (" +
                    placeholders(projects.size()) + ")";
  std::vector<Param> params;
  for (const auto& p : projects) params.push_back(text_param(p));
  const std::string target = query["target"].as_string();
  if (!target.empty()) {
    sql += " AND target = ?";
    params.push_back(text_param(target));
  }
  std::string at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) return false;
  if (!at.empty()) {
    sql += " AND (at < ? OR (at = ? AND id < ?))";
    params.push_back(text_param(at));
    params.push_back(text_param(at));
    params.push_back(text_param(last_id));
  }
  const int64_t limit = limit_of(query);
  sql += " ORDER BY at DESC, id DESC LIMIT ?";
  params.push_back(int_param(limit + 1));
  Stmt st(sql, error);
  if (!st.ok()) return false;
  bind_params(st, params);
  Json items = Json::array();
  while (st.step() == SQLITE_ROW) items.push_back(case_from_stmt(st));
  const bool has_more = static_cast<int64_t>(items.size()) > limit;
  std::string next;
  if (has_more) {
    items = trim_array(items, static_cast<size_t>(limit));
    const Json& last = items.at(items.size() - 1);
    next = cursor_encode(last["at"].as_string(), last["id"].as_string());
  }
  data = Json::object();
  data.set("items", std::move(items));
  data.set("next_cursor", Json(next));
  return true;
}

bool Store::create_case(const Actor& actor, const Json& body, Json& data,
                        Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能写测试资料",
                       {"用 dev/wb/bb/qs/admin 令牌操作"});
    return false;
  }
  const std::string project = pick_project(body);
  if (!require_project_member(actor, project, error)) return false;

  std::string id = body["id"].string_or("");
  std::string name;
  std::string target;
  if (!string_field(body, "name", name, true, error, "提供 name（用例名称）")) {
    return false;
  }
  if (!string_field(body, "target", target, true, error,
                    "提供 target（验收点/页面/接口 ID）")) {
    return false;
  }
  const std::string type = body["type"].string_or("manual");
  const std::string steps = value_as_text(body["steps"]);
  const std::string expect = value_as_text(body["expect"]);
  const std::string candidate = body["candidate"].string_or(
      body["candidate_id"].as_string());
  if (!fetch_candidate_ok(project, candidate, error)) return false;

  if (id.empty()) {
    id = new_id("TC-" + project + "-", 4, error);
    if (id.empty()) return false;
  } else {
    static const std::regex kIdRe(R"(^[A-Za-z0-9._-]{1,64}$)");
    if (!std::regex_match(id, kIdRe)) {
      error = make_error(422, "ACC-422-001", "id 非法",
                         {"id 只能包含字母/数字/._-，长度 1..64"});
      return false;
    }
  }

  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO test_case(id,project_id,name,target,type,steps,expect,candidate_id,at) "
        "VALUES(?,?,?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, project);
    ins.bind(3, name);
    ins.bind(4, target);
    ins.bind(5, type);
    ins.bind(6, steps);
    ins.bind(7, expect);
    if (candidate.empty()) ins.bind_null(8);
    else ins.bind(8, candidate);
    ins.bind(9, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(409, "ACC-409-001", "用例 ID 已存在",
                         {"换一个 id，或省略 id 让服务端生成"});
      rollback_tx();
      return false;
    }
  }
  Json payload = body;
  payload.set("id", Json(id));
  payload.set("project", Json(project));
  if (!audit_append(actor, "case.created", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("id", Json(id));
  data.set("project", Json(project));
  data.set("name", Json(name));
  data.set("target", Json(target));
  data.set("type", Json(type));
  data.set("steps", Json(steps));
  data.set("expect", Json(expect));
  data.set("candidate", Json(candidate));
  data.set("at", Json(at));
  return true;
}

bool Store::import_cases(const Actor& actor, const std::string& project,
                         const Json& items, Json& data, Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能导入测试资料",
                       {"用 dev/wb/bb/qs/admin 令牌操作"});
    return false;
  }
  if (!items.is_array() || items.size() == 0) {
    error = make_error(422, "ACC-422-001", "cases/import 需要非空 JSON 数组",
                       {"请求体传 [{...},{...}]，或 {\"items\":[...]}"});
    return false;
  }
  if (items.size() > 1000) {
    error = make_error(413, "ACC-413-001", "单批导入超过 1000 条",
                       {"拆分为每批 ≤1000 条后重试（>1000 必须分批/异步）"});
    return false;
  }

  struct Prepared {
    std::string id, project, name, target, type, steps, expect, candidate;
  };
  std::vector<Prepared> prepared;
  std::vector<std::string> fixes;
  for (size_t i = 0; i < items.size(); ++i) {
    const Json& item = items.at(i);
    if (!item.is_object()) {
      fixes.push_back("第 " + std::to_string(i) + " 条不是对象");
      continue;
    }
    Prepared p;
    p.project = item["project"].string_or(item["project_id"].string_or(project));
    if (p.project.empty() || !in_project(actor, p.project)) {
      fixes.push_back("第 " + std::to_string(i) + " 条 project 缺失或无权访问");
      continue;
    }
    p.id = item["id"].string_or("");
    p.name = item["name"].string_or("");
    p.target = item["target"].string_or("");
    p.type = item["type"].string_or("manual");
    p.steps = value_as_text(item["steps"]);
    p.expect = value_as_text(item["expect"]);
    p.candidate = item["candidate"].string_or(item["candidate_id"].as_string());
    if (is_blank(p.name) || is_blank(p.target)) {
      fixes.push_back("第 " + std::to_string(i) + " 条缺 name 或 target");
      continue;
    }
    if (!p.candidate.empty()) {
      Error ignored;
      Stmt st("SELECT 1 FROM candidate WHERE id=? AND project_id=?", ignored);
      bool ok = false;
      if (st.ok()) {
        st.bind(1, p.candidate);
        st.bind(2, p.project);
        ok = st.step() == SQLITE_ROW;
      }
      if (!ok) {
        fixes.push_back("第 " + std::to_string(i) + " 条 candidate 不存在或不属于项目");
        continue;
      }
    }
    prepared.push_back(std::move(p));
  }
  if (!fixes.empty()) {
    error = make_error(422, "ACC-422-001", "批量导入存在非法条目", fixes);
    return false;
  }

  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  Json ids = Json::array();
  for (size_t i = 0; i < prepared.size(); ++i) {
    Prepared& p = prepared[i];
    if (p.id.empty()) {
      p.id = new_id("TC-" + p.project + "-", 4, error);
      if (p.id.empty()) {
        rollback_tx();
        return false;
      }
    } else {
      static const std::regex kIdRe(R"(^[A-Za-z0-9._-]{1,64}$)");
      if (!std::regex_match(p.id, kIdRe)) {
        error = make_error(422, "ACC-422-001",
                           "第 " + std::to_string(i) + " 条 id 非法",
                           {"id 只能包含字母/数字/._-，长度 1..64"});
        rollback_tx();
        return false;
      }
    }
    Stmt ins(
        "INSERT INTO test_case(id,project_id,name,target,type,steps,expect,candidate_id,at) "
        "VALUES(?,?,?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, p.id);
    ins.bind(2, p.project);
    ins.bind(3, p.name);
    ins.bind(4, p.target);
    ins.bind(5, p.type);
    ins.bind(6, p.steps);
    ins.bind(7, p.expect);
    if (p.candidate.empty()) ins.bind_null(8);
    else ins.bind(8, p.candidate);
    ins.bind(9, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(409, "ACC-409-001",
                         "第 " + std::to_string(i) + " 条用例 ID 已存在",
                         {"换一个 id，或先 GET /api/v1/cases 检查现有 ID"});
      rollback_tx();
      return false;
    }
    ids.push_back(Json(p.id));
  }
  Json payload = Json::object();
  payload.set("project", Json(project));
  payload.set("count", Json(static_cast<int64_t>(prepared.size())));
  payload.set("ids", ids);
  const std::string audit_target =
      project + ":" + std::to_string(prepared.size());
  if (!audit_append(actor, "case.imported", audit_target, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("imported", Json(static_cast<int64_t>(prepared.size())));
  data.set("ids", ids);
  return true;
}

// ================================================================== 测试环境
bool Store::list_envs(const Actor& actor, const Json& query, Json& data,
                      Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  std::vector<std::string> projects;
  if (!project_list(actor, query, projects, error)) return false;
  std::string sql = std::string(kEnvSelect) + " WHERE project_id IN (" +
                    placeholders(projects.size()) + ")";
  std::vector<Param> params;
  for (const auto& p : projects) params.push_back(text_param(p));
  std::string at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) return false;
  if (!at.empty()) {
    sql += " AND (at < ? OR (at = ? AND id < ?))";
    params.push_back(text_param(at));
    params.push_back(text_param(at));
    params.push_back(text_param(last_id));
  }
  const int64_t limit = limit_of(query);
  sql += " ORDER BY at DESC, id DESC LIMIT ?";
  params.push_back(int_param(limit + 1));
  Stmt st(sql, error);
  if (!st.ok()) return false;
  bind_params(st, params);
  Json items = Json::array();
  while (st.step() == SQLITE_ROW) items.push_back(env_from_stmt(st));
  const bool has_more = static_cast<int64_t>(items.size()) > limit;
  std::string next;
  if (has_more) {
    items = trim_array(items, static_cast<size_t>(limit));
    const Json& last = items.at(items.size() - 1);
    next = cursor_encode(last["at"].as_string(), last["id"].as_string());
  }
  data = Json::object();
  data.set("items", std::move(items));
  data.set("next_cursor", Json(next));
  return true;
}

bool Store::create_env(const Actor& actor, const Json& body, Json& data,
                       Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能写测试环境",
                       {"用 dev/wb/bb/qs/admin 令牌操作"});
    return false;
  }
  const std::string project = pick_project(body);
  if (!require_project_member(actor, project, error)) return false;
  std::string name;
  if (!string_field(body, "name", name, true, error,
                    "提供 name（环境名，如 Win11+Chrome）")) {
    return false;
  }
  const std::string id = new_id("ENV-" + project + "-", 4, error);
  if (id.empty()) return false;
  const std::string os = body["os"].string_or("");
  const std::string browser = body["browser"].string_or("");
  const std::string build = body["build"].string_or("");
  const std::string account = body["account"].string_or("");
  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO test_env(id,project_id,name,os,browser,build,account,at) "
        "VALUES(?,?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, project);
    ins.bind(3, name);
    ins.bind(4, os);
    ins.bind(5, browser);
    ins.bind(6, build);
    ins.bind(7, account);
    ins.bind(8, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
  }
  Json payload = body;
  payload.set("id", Json(id));
  payload.set("project", Json(project));
  if (!audit_append(actor, "env.created", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("id", Json(id));
  data.set("project", Json(project));
  data.set("name", Json(name));
  data.set("os", Json(os));
  data.set("browser", Json(browser));
  data.set("build", Json(build));
  data.set("account", Json(account));
  data.set("at", Json(at));
  return true;
}

// ================================================================== 测试执行
bool Store::list_runs(const Actor& actor, const Json& query, Json& data,
                      Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  std::vector<std::string> projects;
  if (!project_list(actor, query, projects, error)) return false;
  std::string sql = std::string(kRunSelect) + " WHERE project_id IN (" +
                    placeholders(projects.size()) + ")";
  std::vector<Param> params;
  for (const auto& p : projects) params.push_back(text_param(p));
  const std::string candidate = query["candidate"].as_string();
  if (!candidate.empty()) {
    sql += " AND candidate_id = ?";
    params.push_back(text_param(candidate));
  }
  std::string at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) return false;
  if (!at.empty()) {
    sql += " AND (at < ? OR (at = ? AND id < ?))";
    params.push_back(text_param(at));
    params.push_back(text_param(at));
    params.push_back(text_param(last_id));
  }
  const int64_t limit = limit_of(query);
  sql += " ORDER BY at DESC, id DESC LIMIT ?";
  params.push_back(int_param(limit + 1));
  Stmt st(sql, error);
  if (!st.ok()) return false;
  bind_params(st, params);
  Json items = Json::array();
  while (st.step() == SQLITE_ROW) items.push_back(run_from_stmt(st));
  const bool has_more = static_cast<int64_t>(items.size()) > limit;
  std::string next;
  if (has_more) {
    items = trim_array(items, static_cast<size_t>(limit));
    const Json& last = items.at(items.size() - 1);
    next = cursor_encode(last["at"].as_string(), last["id"].as_string());
  }
  data = Json::object();
  data.set("items", std::move(items));
  data.set("next_cursor", Json(next));
  return true;
}

bool Store::create_run(const Actor& actor, const Json& body, Json& data,
                       Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能写测试执行",
                       {"用 dev/wb/bb/qs/admin 令牌操作"});
    return false;
  }
  const std::string project = pick_project(body);
  if (!require_project_member(actor, project, error)) return false;

  const std::string candidate = body["candidate"].string_or(
      body["candidate_id"].as_string());
  if (is_blank(candidate)) {
    error = make_error(422, "ACC-422-001", "缺少 candidate",
                       {"提供 candidate（候选版本 ID）"});
    return false;
  }
  if (!fetch_candidate_ok(project, candidate, error)) return false;

  std::string executor = body["executor"].string_or("");
  if (is_blank(executor)) executor = actor.user_id;
  const std::string env = body["env"].string_or("");
  if (is_blank(env)) {
    error = make_error(422, "ACC-422-001", "缺少 env",
                       {"提供 env（环境 ID 或环境名）"});
    return false;
  }

  std::vector<std::string> case_ids;
  if (!string_list(body["case_ids"], case_ids)) {
    error = make_error(422, "ACC-422-001", "case_ids 必须是非空字符串数组",
                       {"case_ids 填本次执行的用例 ID 列表"});
    return false;
  }
  std::vector<std::string> evidence_ids;
  if (!string_list(body["evidence_ids"], evidence_ids)) {
    error = make_error(422, "ACC-422-001", "evidence_ids 必须是非空字符串数组",
                       {"先上传证据，再把 evidence_id 填进 evidence_ids"});
    return false;
  }
  {
    std::set<std::string> uniq(case_ids.begin(), case_ids.end());
    if (uniq.size() != case_ids.size()) {
      error = make_error(422, "ACC-422-001", "case_ids 存在重复项",
                         {"去重后再提交；passed+failed+blocked 必须等于用例数"});
      return false;
    }
  }

  int64_t passed = 0;
  int64_t failed = 0;
  int64_t blocked = 0;
  std::vector<std::string> fixes;
  for (const char* key : {"passed", "failed", "blocked"}) {
    const Json* v = body.find(key);
    if (!v || !v->is_number()) {
      fixes.push_back(std::string("补充 ") + key + "（非负整数）");
      continue;
    }
    const int64_t n = v->as_int(-1);
    if (n < 0) {
      fixes.push_back(std::string(key) + " 必须是非负整数");
      continue;
    }
    if (std::string(key) == "passed") passed = n;
    else if (std::string(key) == "failed") failed = n;
    else blocked = n;
  }
  if (!fixes.empty()) {
    error = make_error(422, "ACC-422-001", "runs 统计字段缺失或非法", fixes);
    return false;
  }
  if (passed + failed + blocked != static_cast<int64_t>(case_ids.size())) {
    error = make_error(
        422, "ACC-422-001", "passed+failed+blocked 必须等于 case_ids 数量",
        {"当前 passed=" + std::to_string(passed) + " + failed=" +
             std::to_string(failed) + " + blocked=" + std::to_string(blocked) +
             " = " + std::to_string(passed + failed + blocked) +
             "，而 case_ids 有 " + std::to_string(case_ids.size()) + " 条"});
    return false;
  }

  {
    std::string sql = "SELECT id FROM test_case WHERE project_id=? AND id IN (" +
                      placeholders(case_ids.size()) + ")";
    Stmt st(sql, error);
    if (!st.ok()) return false;
    int idx = 1;
    st.bind(idx++, project);
    for (const auto& id : case_ids) st.bind(idx++, id);
    std::set<std::string> found;
    while (st.step() == SQLITE_ROW) found.insert(st.text(0));
    std::vector<std::string> missing;
    for (const auto& id : case_ids) {
      if (!found.count(id)) missing.push_back(id);
    }
    if (!missing.empty()) {
      std::vector<std::string> f;
      for (const auto& id : missing) f.push_back("case 不存在或不属于项目：" + id);
      error = make_error(422, "ACC-422-001", "case_ids 含未知用例", f);
      return false;
    }
  }

  {
    std::set<std::string> uniq(evidence_ids.begin(), evidence_ids.end());
    if (uniq.size() != evidence_ids.size()) {
      error = make_error(422, "ACC-422-001", "evidence_ids 存在重复项",
                         {"去重后再提交"});
      return false;
    }
    std::string sql = "SELECT id FROM evidence WHERE origin_project=? AND id IN (" +
                      placeholders(evidence_ids.size()) + ")";
    Stmt st(sql, error);
    if (!st.ok()) return false;
    int idx = 1;
    st.bind(idx++, project);
    for (const auto& id : evidence_ids) st.bind(idx++, id);
    std::set<std::string> found;
    while (st.step() == SQLITE_ROW) found.insert(st.text(0));
    std::vector<std::string> missing;
    for (const auto& id : evidence_ids) {
      if (!found.count(id)) missing.push_back(id);
    }
    if (!missing.empty()) {
      std::vector<std::string> f;
      for (const auto& id : missing) {
        f.push_back("evidence 不存在或不属于项目：" + id);
      }
      error = make_error(422, "ACC-422-003", "evidence_ids 含未知证据", f);
      return false;
    }
  }

  const std::string id = new_id("RUN-" + project + "-", 4, error);
  if (id.empty()) return false;
  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO test_run(id,project_id,candidate_id,executor,env,case_ids_json,"
        "evidence_ids_json,passed,failed,blocked,note,at) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, project);
    ins.bind(3, candidate);
    ins.bind(4, executor);
    ins.bind(5, env);
    ins.bind(6, strings_to_json(case_ids).dump());
    ins.bind(7, strings_to_json(evidence_ids).dump());
    ins.bind(8, passed);
    ins.bind(9, failed);
    ins.bind(10, blocked);
    ins.bind(11, body["note"].string_or(""));
    ins.bind(12, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
  }
  Json payload = body;
  payload.set("id", Json(id));
  payload.set("project", Json(project));
  if (!audit_append(actor, "run.created", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("id", Json(id));
  data.set("project", Json(project));
  data.set("candidate", Json(candidate));
  data.set("executor", Json(executor));
  data.set("env", Json(env));
  data.set("case_ids", strings_to_json(case_ids));
  data.set("evidence_ids", strings_to_json(evidence_ids));
  data.set("passed", Json(passed));
  data.set("failed", Json(failed));
  data.set("blocked", Json(blocked));
  data.set("note", Json(body["note"].string_or("")));
  data.set("at", Json(at));
  return true;
}

// ================================================================== 证据
namespace {
std::string infer_mime(const std::string& ext, const std::string& given) {
  if (!given.empty() && given != "application/octet-stream") return given;
  if (ext == "png") return "image/png";
  if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
  if (ext == "gif") return "image/gif";
  if (ext == "webp") return "image/webp";
  if (ext == "svg") return "image/svg+xml";
  if (ext == "pdf") return "application/pdf";
  if (ext == "json") return "application/json";
  if (ext == "jsonl") return "application/x-ndjson";
  if (ext == "csv") return "text/csv";
  if (ext == "txt" || ext == "log" || ext == "md" || ext == "patch" ||
      ext == "diff" || ext == "trace") {
    return "text/plain; charset=utf-8";
  }
  if (ext == "html" || ext == "htm") return "text/html; charset=utf-8";
  if (ext == "xml") return "application/xml";
  if (ext == "zip") return "application/zip";
  if (ext == "mp4") return "video/mp4";
  if (ext == "webm") return "video/webm";
  return "application/octet-stream";
}
}  // namespace

bool Store::target_exists(const std::string& target) {
  if (target.empty()) return false;
  // 工单与缺口都可能作为证据锚点；表名固定，不做字符串拼接，避免注入
  const char* sqls[] = {
      "SELECT 1 FROM work_order WHERE id=? LIMIT 1",
      "SELECT 1 FROM finding WHERE id=? LIMIT 1",
  };
  for (const char* sql : sqls) {
    ahdb::Stmt st(sql);
    st.bind(1, target);
    if (st.step()) return true;
  }
  return false;
}

bool Store::upload_evidence(const Actor& actor, const std::string& project,
                            const std::string& candidate, const std::string& target,
                            const std::string& filename,
                            const std::string& content_type,
                            const std::string& content,
                            const std::string& declared_sha, Json& data,
                            Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能上传证据",
                       {"用 dev/wb/bb/qs/probe 令牌上传"});
    return false;
  }
  // evidence.role 的 CHECK 只允许 dev/wb/bb/qs/probe；admin 归入 qs（审计里保留原角色）。
  std::string evidence_role = actor.role;
  if (evidence_role == "admin") evidence_role = "qs";
  if (evidence_role != "dev" && evidence_role != "wb" && evidence_role != "bb" &&
      evidence_role != "qs" && evidence_role != "probe") {
    error = make_error(403, "ACC-403-001", "当前角色不能作为证据来源角色",
                       {"evidence.role 只允许 dev/wb/bb/qs/probe"});
    return false;
  }
  if (!require_project_member(actor, project, error)) return false;
  if (!fetch_candidate_ok(project, candidate, error)) return false;

  const int64_t kMax = 100LL * 1024 * 1024;
  if (content.empty()) {
    error = make_error(422, "ACC-422-004", "空文件（0 字节）不能作为证据",
                       {"换一个非空文件；0 字节截图/日志没有证明力"});
    return false;
  }
  if (static_cast<int64_t>(content.size()) > kMax) {
    error = make_error(413, "ACC-413-001", "证据超过 100MB 上限",
                       {"压缩后重传；>100MB 的分片上传留 D2"});
    return false;
  }

  const std::string orig_name = basename_safe(filename);
  const std::string ext = lower_ext(orig_name);
  if (!is_allowed_evidence_ext(ext)) {
    error = make_error(422, "ACC-422-004", "证据类型不在白名单",
                       {"允许 png/jpg/pdf/txt/log/json/zip/mp4 等；"
                        "可执行文件/脚本不收"});
    return false;
  }
  const std::string mime = infer_mime(ext, content_type);

  const std::string sha = ahsha::sha256Hex(content);
  const std::string declared = to_lower_ascii(trim_copy(declared_sha));
  if (!declared.empty()) {
    if (!is_hex64(declared)) {
      error = make_error(422, "ACC-422-002",
                         "客户端声明的 sha256 不是 64 位十六进制",
                         {"声明值应是 64 hex；不确定就省略该字段由服务端计算"});
      return false;
    }
    if (declared != sha) {
      error = make_error(422, "ACC-422-002", "证据 SHA256 与客户端声明不一致",
                         {"服务端复算=" + sha + "，声明=" + declared +
                          "；确认文件未被篡改后重传"});
      return false;
    }
  }

  bool created = false;
  if (!write_blob(sha, content, created, error)) return false;

  {
    Stmt st(
        "SELECT id,bytes,mime,orig_name,origin_project,COALESCE(candidate_id,''),"
        "server_at FROM evidence WHERE sha256=?",
        error);
    if (!st.ok()) {
      remove_blob_if_created(sha, created);
      return false;
    }
    st.bind(1, sha);
    if (st.step() == SQLITE_ROW) {
      const std::string existing_id = st.text(0);
      const std::string existing_project = st.text(4);
      const std::string existing_candidate = st.text(5);
      if (existing_project != project) {
        remove_blob_if_created(sha, created);
        error = make_error(409, "ACC-409-002",
                           "相同内容已存在于其他项目，拒绝跨项目复用证据",
                           {"不要跨项目复用同一文件；如需引用请在本项目重新取证"});
        return false;
      }
      if (!candidate.empty() && !existing_candidate.empty() &&
          existing_candidate != candidate) {
        remove_blob_if_created(sha, created);
        error = make_error(409, "ACC-409-002", "相同内容已绑定其他候选",
                           {"同 sha 同候选幂等；换候选请换文件或显式复用原记录"});
        return false;
      }
      data = Json::object();
      data.set("evidence_id", Json(existing_id));
      data.set("id", Json(existing_id));
      data.set("sha256", Json(sha));
      data.set("size", Json(st.integer(1)));
      data.set("stored", Json(false));
      data.set("idempotent", Json(true));
      data.set("project", Json(existing_project));
      data.set("candidate",
               Json(existing_candidate.empty() ? candidate : existing_candidate));
      data.set("target", Json(target));
      data.set("mime", Json(st.text(2)));
      data.set("orig_name", Json(st.text(3)));
      data.set("at", Json(st.text(6)));
      return true;
    }
  }

  const std::string id = random_evidence_id(error);
  if (id.empty()) {
    remove_blob_if_created(sha, created);
    return false;
  }

  if (!begin_tx(error)) {
    remove_blob_if_created(sha, created);
    return false;
  }
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    remove_blob_if_created(sha, created);
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO evidence(id,sha256,bytes,mime,orig_name,origin_project,"
        "candidate_id,role,sensitivity,server_at) VALUES(?,?,?,?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      remove_blob_if_created(sha, created);
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, sha);
    ins.bind(3, static_cast<int64_t>(content.size()));
    ins.bind(4, mime);
    ins.bind(5, orig_name);
    ins.bind(6, project);
    if (candidate.empty()) ins.bind_null(7);
    else ins.bind(7, candidate);
    ins.bind(8, evidence_role);
    ins.bind(9, "internal");
    ins.bind(10, at);
    if (ins.step() != SQLITE_DONE) {
      rollback_tx();
      // UNIQUE(sha256) 并发冲突：回查并返回已有记录（幂等）。
      Stmt again(
          "SELECT id,bytes,mime,orig_name,origin_project,COALESCE(candidate_id,''),"
          "server_at FROM evidence WHERE sha256=?",
          error);
      if (again.ok()) {
        again.bind(1, sha);
        if (again.step() == SQLITE_ROW && again.text(4) == project) {
          data = Json::object();
          data.set("evidence_id", Json(again.text(0)));
          data.set("id", Json(again.text(0)));
          data.set("sha256", Json(sha));
          data.set("size", Json(again.integer(1)));
          data.set("stored", Json(false));
          data.set("idempotent", Json(true));
          data.set("project", Json(project));
          data.set("candidate", Json(again.text(5)));
          data.set("target", Json(target));
          data.set("mime", Json(again.text(2)));
          data.set("orig_name", Json(again.text(3)));
          data.set("at", Json(again.text(6)));
          return true;
        }
      }
      remove_blob_if_created(sha, created);
      return false;
    }
  }
  Json payload = Json::object();
  payload.set("evidence_id", Json(id));
  payload.set("project", Json(project));
  payload.set("candidate", Json(candidate));
  payload.set("target", Json(target));
  payload.set("sha256", Json(sha));
  payload.set("bytes", Json(static_cast<int64_t>(content.size())));
  payload.set("orig_name", Json(orig_name));
  payload.set("declared_sha256", Json(declared));
  if (!audit_append(actor, "evidence.uploaded", id, payload, error)) {
    rollback_tx();
    remove_blob_if_created(sha, created);
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    remove_blob_if_created(sha, created);
    return false;
  }

  data = Json::object();
  data.set("evidence_id", Json(id));
  data.set("id", Json(id));
  data.set("sha256", Json(sha));
  data.set("size", Json(static_cast<int64_t>(content.size())));
  data.set("stored", Json(true));
  data.set("idempotent", Json(false));
  data.set("project", Json(project));
  data.set("candidate", Json(candidate));
  data.set("target", Json(target));
  data.set("mime", Json(mime));
  data.set("orig_name", Json(orig_name));
  data.set("at", Json(at));
  return true;
}

bool Store::get_evidence(const Actor& actor, const std::string& id, Json& data,
                         Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  EvidenceRow row;
  if (!fetch_evidence(actor, id, row, error)) return false;
  const fs::path path = blob_path(row.sha256);
  std::error_code ec;
  const bool exists = fs::exists(path, ec) && !ec;
  int64_t disk_size = 0;
  if (exists) disk_size = static_cast<int64_t>(fs::file_size(path, ec));

  data = Json::object();
  data.set("evidence_id", Json(row.id));
  data.set("id", Json(row.id));
  data.set("sha256", Json(row.sha256));
  data.set("size", Json(row.bytes));
  data.set("bytes", Json(row.bytes));
  data.set("mime", Json(row.mime));
  data.set("orig_name", Json(row.orig_name));
  data.set("project", Json(row.project));
  data.set("origin_project", Json(row.project));
  data.set("candidate", Json(row.candidate));
  data.set("role", Json(row.role));
  data.set("sensitivity", Json(row.sensitivity));
  data.set("at", Json(row.at));
  data.set("target", Json(evidence_target(row.id)));
  data.set("blob_exists", Json(exists));
  data.set("blob_size", Json(disk_size));
  return true;
}

bool Store::evidence_content(const Actor& actor, const std::string& id,
                             std::string& bytes, std::string& mime,
                             std::string& filename, std::string& sha256,
                             Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  EvidenceRow row;
  if (!fetch_evidence(actor, id, row, error)) return false;
  if (!read_file(blob_path(row.sha256), bytes, error)) return false;
  mime = row.mime.empty() ? "application/octet-stream" : row.mime;
  filename = row.orig_name;
  sha256 = row.sha256;
  return true;
}

bool Store::verify_evidence(const Actor& actor, const std::string& id, Json& data,
                            Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  EvidenceRow row;
  if (!fetch_evidence(actor, id, row, error)) return false;
  const fs::path path = blob_path(row.sha256);
  std::error_code ec;
  if (!fs::exists(path, ec) || ec) {
    error = make_error(404, "ACC-404-001", "证据 blob 不存在，无法复算",
                       {"重新上传该证据；blob 与元数据不一致时以本结果为准"});
    return false;
  }
  std::string bytes;
  if (!read_file(path, bytes, error)) return false;
  const std::string computed = ahsha::sha256Hex(bytes);
  const bool match = computed == row.sha256;
  data = Json::object();
  data.set("evidence_id", Json(row.id));
  data.set("sha256", Json(row.sha256));
  data.set("computed_sha256", Json(computed));
  data.set("match", Json(match));
  data.set("size", Json(static_cast<int64_t>(bytes.size())));
  data.set("stored_size", Json(row.bytes));
  data.set("blob_exists", Json(true));
  return true;
}

// ================================================================== 复核
bool Store::list_reviews(const Actor& actor, const Json& query, Json& data,
                         Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  std::vector<std::string> projects;
  if (!project_list(actor, query, projects, error)) return false;
  std::string sql = std::string(kReviewSelect) + " WHERE project_id IN (" +
                    placeholders(projects.size()) + ")";
  std::vector<Param> params;
  for (const auto& p : projects) params.push_back(text_param(p));
  const std::string subject = query["subject"].as_string();
  if (!subject.empty()) {
    sql += " AND subject = ?";
    params.push_back(text_param(subject));
  }
  std::string at;
  std::string last_id;
  if (!cursor_decode(query["cursor"].as_string(), at, last_id, error)) return false;
  if (!at.empty()) {
    sql += " AND (at < ? OR (at = ? AND id < ?))";
    params.push_back(text_param(at));
    params.push_back(text_param(at));
    params.push_back(text_param(last_id));
  }
  const int64_t limit = limit_of(query);
  sql += " ORDER BY at DESC, id DESC LIMIT ?";
  params.push_back(int_param(limit + 1));
  Stmt st(sql, error);
  if (!st.ok()) return false;
  bind_params(st, params);
  Json items = Json::array();
  while (st.step() == SQLITE_ROW) items.push_back(review_from_stmt(st));
  const bool has_more = static_cast<int64_t>(items.size()) > limit;
  std::string next;
  if (has_more) {
    items = trim_array(items, static_cast<size_t>(limit));
    const Json& last = items.at(items.size() - 1);
    next = cursor_encode(last["at"].as_string(), last["id"].as_string());
  }
  data = Json::object();
  data.set("items", std::move(items));
  data.set("next_cursor", Json(next));
  return true;
}

bool Store::create_review(const Actor& actor, const Json& body, Json& data,
                          Error& error) {
  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  if (actor.role == "client") {
    error = make_error(403, "ACC-403-001", "只读角色不能写复核",
                       {"用 dev/wb/bb/qs/admin 令牌操作"});
    return false;
  }
  const std::string project = pick_project(body);
  if (!require_project_member(actor, project, error)) return false;

  std::string subject;
  std::string author;
  std::string reviewer;
  std::string method;
  if (!string_field(body, "subject", subject, true, error,
                    "补充 subject（被复核对象 ID，如 F-0004）")) {
    return false;
  }
  if (!string_field(body, "author", author, true, error,
                    "补充 author（原提交人）")) {
    return false;
  }
  if (!string_field(body, "reviewer", reviewer, true, error,
                    "补充 reviewer（复核人，必须≠author）")) {
    return false;
  }
  if (!string_field(body, "method", method, true, error,
                    "补充 method（复核方法，如 复跑命令/比对哈希）")) {
    return false;
  }
  const std::string verdict = body["verdict"].string_or("");
  if (verdict != "一致" && verdict != "不一致" && verdict != "无法判定") {
    error = make_error(422, "ACC-422-001", "verdict 非法",
                       {"verdict 只能是 一致 / 不一致 / 无法判定"});
    return false;
  }
  // 复核人必须是当前登录用户：客户端传谁不算数（否则可冒用他人名义复核，红队 A6）
  {
    const std::string claimed = trim_copy(reviewer);
    if (!claimed.empty() && claimed != trim_copy(actor.user_id)) {
      error = make_error(
          422, "ACC-422-010",
          "reviewer 必须是当前登录用户（传的是 " + claimed + "，当前是 " + actor.user_id + "）",
          {"不要手填 reviewer，服务端会写入当前账号",
           "复核必须由真实的人执行，冒名复核会让独立复核失效"});
      return false;
    }
    reviewer = actor.user_id.empty() ? claimed : actor.user_id;
  }
  // author 必须是真实存在的账号（WB2-02）：允许填幽灵 ID 就能伪造「独立复核」
  {
    ahdb::Stmt au("SELECT 1 FROM app_user WHERE id=? OR username=? LIMIT 1");
    au.bind(1, trim_copy(author)).bind(2, trim_copy(author));
    if (!au.step()) {
      error = make_error(422, "ACC-422-011",
                         "author 不是系统中的账号：" + trim_copy(author),
                         {"author 填原提交人的账号 ID 或用户名",
                          "不要填不存在的人，否则独立复核无法成立"});
      return false;
    }
  }
  if (trim_copy(author) == trim_copy(reviewer)) {
    error = make_error(422, "ACC-422-001", "reviewer 不能等于 author",
                       {"复核必须由另一人执行；换一个复核账号"});
    return false;
  }

  const std::string evidence = value_as_text(body["evidence"]);
  static const std::regex kHash(R"(([0-9a-fA-F]{32,64}))");
  static const std::regex kCmd(
      R"((^|[\s`"'])(curl|python3?|pytest|npm|pnpm|node|git|sqlite3|bash|sh|pwsh|powershell|cmake|cl|g\+\+|dotnet|java|mvn|gradle|docker|kubectl)\b)",
      std::regex::icase);
  static const std::regex kNum(R"(\b\d+(\.\d+)?\b)");
  if (is_blank(evidence) ||
      (!std::regex_search(evidence, kHash) &&
       !std::regex_search(evidence, kCmd) &&
       !std::regex_search(evidence, kNum))) {
    error = make_error(
        422, "ACC-422-001", "evidence 缺少可复算特征（哈希/命令/数字）",
        {"evidence 写明 sha256（64 hex）、可复跑命令（curl/pytest/...）"
         "或可核对数字（耗时/计数）"});
    return false;
  }

  const std::string id = new_id("RV-" + project + "-", 4, error);
  if (id.empty()) return false;
  if (!begin_tx(error)) return false;
  const std::string at = now_iso(error);
  if (at.empty()) {
    rollback_tx();
    return false;
  }
  {
    Stmt ins(
        "INSERT INTO review_record(id,project_id,subject,author,reviewer,method,"
        "evidence,verdict,at) VALUES(?,?,?,?,?,?,?,?,?)",
        error);
    if (!ins.ok()) {
      rollback_tx();
      return false;
    }
    ins.bind(1, id);
    ins.bind(2, project);
    ins.bind(3, subject);
    ins.bind(4, author);
    ins.bind(5, reviewer);
    ins.bind(6, method);
    ins.bind(7, evidence);
    ins.bind(8, verdict);
    ins.bind(9, at);
    if (ins.step() != SQLITE_DONE) {
      error = make_error(500, "ACC-500-001", sqlite3_errmsg(db_handle()));
      rollback_tx();
      return false;
    }
  }
  Json payload = body;
  payload.set("id", Json(id));
  payload.set("project", Json(project));
  if (!audit_append(actor, "review.created", id, payload, error)) {
    rollback_tx();
    return false;
  }
  if (!commit_tx(error)) {
    rollback_tx();
    return false;
  }
  data = Json::object();
  data.set("id", Json(id));
  data.set("project", Json(project));
  data.set("subject", Json(subject));
  data.set("author", Json(author));
  data.set("reviewer", Json(reviewer));
  data.set("method", Json(method));
  data.set("evidence", Json(evidence));
  data.set("verdict", Json(verdict));
  data.set("at", Json(at));
  return true;
}

// ================================================================== HTTP 辅助
Actor actor_from(const std::string& user_id, const std::string& role,
                 const std::string& token_id,
                 const std::vector<std::string>& projects) {
  Actor a;
  a.user_id = user_id;
  a.role = role;
  a.token_id = token_id;
  a.projects = projects;
  // 令牌 → 租户（缺列/历史行/找不到都回退 T-DEFAULT）
  a.tenant_id = ahtenant::token_tenant_id(token_id);

  // 边界判定只能有一处语义（WB-01）：deny-by-default。
  //   - admin：显式全项目（平台管理员，唯一例外）
  //   - 其它角色：只认 token 里声明的项目 + 当前有效的 project_member，绝不因"空"而放行
  //   - projects 为空 => 没有任何项目可访问（访问一律 404）
  if (role == "admin") {
    sqlite3* db = db_handle();
    if (db) {
      sqlite3_stmt* st = nullptr;
      if (sqlite3_prepare_v2(db, "SELECT id FROM project ORDER BY id", -1, &st,
                             nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
          const unsigned char* p = sqlite3_column_text(st, 0);
          if (p) a.projects.emplace_back(reinterpret_cast<const char*>(p));
        }
        sqlite3_finalize(st);
      }
    }
    return a;
  }
  // 合并"当前有效成员关系"：被移除成员的令牌即使仍声明该项目，也不再生效（WB-02）
  sqlite3* db = db_handle();
  if (db && !user_id.empty()) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(
            db,
            "SELECT project_id FROM project_member WHERE user_id=? "
            "AND (deleted_at IS NULL OR deleted_at='')",
            -1, &st, nullptr) == SQLITE_OK) {
      sqlite3_bind_text(st, 1, user_id.c_str(), -1, SQLITE_TRANSIENT);
      std::vector<std::string> alive;
      while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* p = sqlite3_column_text(st, 0);
        if (p) alive.emplace_back(reinterpret_cast<const char*>(p));
      }
      sqlite3_finalize(st);
      // 以「当前有效成员」为准（不再与令牌快照取交集）：
      // 令牌里的项目列表是登录时的快照，新建项目后旧令牌会看不到自己的新项目（BB4-F02）。
      // 安全性由「实时成员关系」保证：被移除的成员下一次请求就会掉出 alive。
      a.projects = alive;
    }
  }
  // 第三层（多租户）：项目可见性 = 该项目属于当前租户范围。
  // 这里把 a.projects 收敛为「当前租户下的项目 ∩ 用户可访问」，其它 api_*.cpp 的
  // 白名单判断因此自动获得租户边界，不需要各自改一遍；越界后续一律走 404。
  const std::vector<std::string> tenant_scope =
      ahtenant::effective_tenant_scope(user_id, a.tenant_id, false);
  a.projects = ahtenant::narrow_projects(a.projects, tenant_scope);
  // 租户成员对本租户内的项目可见（"项目属于我的租户即可见"，不必逐个项目授权）。
  // 没有任何 tenant_member 关系的存量账号保持原有 project_member 语义（不展开）。
  if (!ahtenant::active_tenant_ids(user_id).empty()) {
    for (const auto& pid : ahtenant::projects_in_tenants(tenant_scope)) {
      bool seen = false;
      for (const auto& p : a.projects) {
        if (p == pid) {
          seen = true;
          break;
        }
      }
      if (!seen) a.projects.push_back(pid);
    }
  }
  return a;
}

void respond_ok(httplib::Response& res, const Json& data) {
  Json body = Json::object();
  body.set("ok", Json(true));
  body.set("data", data);
  res.status = 200;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

void respond_error(httplib::Response& res, const Error& error) {
  Json body = Json::object();
  body.set("ok", Json(false));
  body.set("error", Json(error.message));
  body.set("code", Json(error.code));
  Json fixes = Json::array();
  for (const auto& fix : error.fixes) fixes.push_back(Json(fix));
  body.set("fixes", fixes);
  res.status = error.status;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

std::string query_param(const httplib::Request& req, const std::string& name,
                        const std::string& def) {
  if (!req.has_param(name)) return def;
  return req.get_param_value(name);
}

Json query_to_json(const httplib::Request& req,
                   const std::vector<std::string>& names) {
  Json q = Json::object();
  for (const auto& name : names) {
    if (req.has_param(name)) q.set(name, Json(req.get_param_value(name)));
  }
  return q;
}

bool read_json_body(const httplib::Request& req, Json& body, Error& error) {
  if (!read_json_any(req, body, error)) return false;
  if (!body.is_object()) {
    error = make_error(400, "ACC-400-001", "请求体必须是 JSON 对象",
                       {"顶层用 {...}，不要传数组或标量；批量导入用 items 包装"});
    return false;
  }
  return true;
}

bool read_json_any(const httplib::Request& req, Json& value, Error& error) {
  const std::string content_type = req.get_header_value("Content-Type");
  const std::string lowered = to_lower_ascii(content_type);
  if (lowered.rfind("application/json", 0) != 0) {
    error = make_error(400, "ACC-400-001", "请求必须使用 application/json",
                       {"加 -H 'Content-Type: application/json'；"
                        "不接受 form-urlencoded"});
    return false;
  }
  if (is_blank(req.body)) {
    error = make_error(400, "ACC-400-001", "请求体为空",
                       {"提供 JSON 请求体，例如 {\"project\":\"ENG\"}"});
    return false;
  }
  std::string parse_error;
  if (!Json::parse(req.body, value, parse_error)) {
    error = make_error(400, "ACC-400-001", "JSON 解析失败：" + parse_error,
                       {"检查引号/逗号/括号；或先 GET 详情再复制字段"});
    return false;
  }
  return true;
}

}  // namespace ahbiz
