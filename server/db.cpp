// db.cpp — SQLite 打开/迁移/审计链/语句包装
#include "db.h"

#include <filesystem>
#include <stdexcept>

#include "util.h"

namespace {
sqlite3* g_db = nullptr;
std::recursive_mutex g_mutex;

bool exec_raw(const std::string& sql, std::string& err) {
  if (!g_db) {
    err = "数据库未初始化";
    return false;
  }
  char* errmsg = nullptr;
  int rc = sqlite3_exec(g_db, sql.c_str(), nullptr, nullptr, &errmsg);
  if (rc != SQLITE_OK) {
    err = errmsg ? errmsg : sqlite3_errmsg(g_db);
    if (errmsg) sqlite3_free(errmsg);
    return false;
  }
  if (errmsg) sqlite3_free(errmsg);
  return true;
}
}  // namespace

sqlite3* db_handle() { return g_db; }

void exec_or_throw(const std::string& sql) {
  std::string err;
  if (!exec_raw(sql, err)) throw std::runtime_error(err);
}

namespace ahdb {

std::recursive_mutex& mutex() { return g_mutex; }

bool open(const std::string& path, std::string& err) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (g_db) return true;

  std::error_code ec;
  std::filesystem::path p(path);
  if (p.has_parent_path() && !p.parent_path().empty()) {
    std::filesystem::create_directories(p.parent_path(), ec);
    if (ec) {
      err = "无法创建数据库目录：" + p.parent_path().string() + "（" + ec.message() + "）";
      return false;
    }
  }

  sqlite3* db = nullptr;
  int rc = sqlite3_open_v2(path.c_str(), &db,
                           SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                           nullptr);
  if (rc != SQLITE_OK) {
    err = db ? sqlite3_errmsg(db) : "sqlite3_open_v2 失败";
    if (db) sqlite3_close(db);
    return false;
  }
  g_db = db;
  sqlite3_busy_timeout(g_db, 5000);

  const char* pragmas =
      "PRAGMA journal_mode = WAL;"
      "PRAGMA synchronous = NORMAL;"
      "PRAGMA foreign_keys = ON;"
      "PRAGMA busy_timeout = 5000;";
  if (!exec_raw(pragmas, err)) {
    close();
    return false;
  }
  return true;
}

void close() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (g_db) {
    sqlite3_close(g_db);
    g_db = nullptr;
  }
}

bool alive() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!g_db) return false;
  sqlite3_stmt* stmt = nullptr;
  int rc = sqlite3_prepare_v2(g_db, "SELECT 1", -1, &stmt, nullptr);
  if (rc != SQLITE_OK) return false;
  rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return rc == SQLITE_ROW;
}

bool migrate(const std::string& db_dir, const std::vector<std::string>& files,
             std::vector<std::string>& applied, std::string& err) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!g_db) {
    err = "数据库未初始化";
    return false;
  }
  for (const auto& file : files) {
    std::filesystem::path path = std::filesystem::path(db_dir) / file;
    bool ok = false;
    std::string sql = ah::read_file(path.string(), ok);
    if (!ok) {
      err = "读取迁移脚本失败：" + path.string();
      return false;
    }
    if (!exec_raw(sql, err)) {
      err = "执行迁移脚本失败：" + file + "：" + err;
      return false;
    }
    applied.push_back(file);
  }
  return true;
}

bool append_audit(const std::string& actor, const std::string& role,
                  const std::string& action, const std::string& target,
                  const std::string& detail, std::string& err) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!g_db) {
    err = "数据库未初始化";
    return false;
  }
  if (!exec_raw("BEGIN IMMEDIATE", err)) return false;

  try {
    // 规范（docs/审计链canonical规范_V0.1.md）：
    //   canonical = json.dumps({action,actor,at,detail,prev_hash,role,seq,server_at,target},
    //                          ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    // 顺序：先取 seq = MAX(seq)+1，再取上一行 hash，二者参与哈希，最后 INSERT。
    int64_t seq = 1;
    {
      Stmt q("SELECT COALESCE(MAX(seq), 0) + 1 FROM audit_event");
      if (q.step()) seq = q.integer(0);
    }
    std::string prev(64, '0');
    {
      Stmt q("SELECT hash FROM audit_event ORDER BY seq DESC LIMIT 1");
      if (q.step()) prev = q.text(0);
    }
    if (prev.size() != 64) prev.assign(64, '0');

    const std::string at = ah::now_iso8601();
    const std::string server_at = at;
    const auto jstr = [](const std::string& value) {
      // 键排序由拼接顺序保证；字符串按 JSON 规则转义（中文原样 UTF-8）
      return ah::Json::text(value).dump();
    };
    const std::string canonical =
        "{\"action\":" + jstr(action) +
        ",\"actor\":" + jstr(actor) +
        ",\"at\":" + jstr(at) +
        ",\"detail\":" + jstr(detail) +
        ",\"prev_hash\":" + jstr(prev) +
        ",\"role\":" + jstr(role) +
        ",\"seq\":" + std::to_string(seq) +
        ",\"server_at\":" + jstr(server_at) +
        ",\"target\":" + jstr(target) + "}";
    const std::string hash = ah::sha256_hex(canonical);

    Stmt ins(
        "INSERT INTO audit_event(seq, prev_hash, hash, at, actor, role, action, target, "
        "detail, server_at) VALUES(?,?,?,?,?,?,?,?,?,?)");
    ins.bind(1, seq)
        .bind(2, prev)
        .bind(3, hash)
        .bind(4, at)
        .bind(5, actor)
        .bind(6, role)
        .bind(7, action)
        .bind(8, target)
        .bind(9, detail)
        .bind(10, server_at);
    while (ins.step()) {
      // INSERT 无结果行
    }
  } catch (const std::exception& e) {
    std::string ignored;
    exec_raw("ROLLBACK", ignored);
    err = e.what();
    return false;
  }

  if (!exec_raw("COMMIT", err)) {
    std::string ignored;
    exec_raw("ROLLBACK", ignored);
    return false;
  }
  return true;
}

// ------------------------------------------------------------------ Stmt
Stmt::Stmt(const std::string& sql) {
  if (!g_db) throw std::runtime_error("数据库未初始化");
  int rc = sqlite3_prepare_v2(g_db, sql.c_str(), -1, &stmt_, nullptr);
  if (rc != SQLITE_OK) {
    std::string msg = sqlite3_errmsg(g_db);
    throw std::runtime_error("SQL 预处理失败：" + msg + "；SQL=" + sql);
  }
}

Stmt::~Stmt() {
  if (stmt_) sqlite3_finalize(stmt_);
}

Stmt& Stmt::bind(int index, const std::string& value) {
  if (sqlite3_bind_text(stmt_, index, value.c_str(), static_cast<int>(value.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK) {
    throw std::runtime_error(std::string("SQL 绑定失败：") + sqlite3_errmsg(g_db));
  }
  return *this;
}

Stmt& Stmt::bind(int index, int64_t value) {
  if (sqlite3_bind_int64(stmt_, index, value) != SQLITE_OK) {
    throw std::runtime_error(std::string("SQL 绑定失败：") + sqlite3_errmsg(g_db));
  }
  return *this;
}

Stmt& Stmt::bind_null(int index) {
  if (sqlite3_bind_null(stmt_, index) != SQLITE_OK) {
    throw std::runtime_error(std::string("SQL 绑定失败：") + sqlite3_errmsg(g_db));
  }
  return *this;
}

bool Stmt::step() {
  int rc = sqlite3_step(stmt_);
  if (rc == SQLITE_ROW) return true;
  if (rc == SQLITE_DONE) return false;
  throw std::runtime_error(std::string("SQL 执行失败：") + sqlite3_errmsg(g_db));
}

std::string Stmt::text(int col) const {
  const unsigned char* p = sqlite3_column_text(stmt_, col);
  int n = sqlite3_column_bytes(stmt_, col);
  if (!p) return {};
  return std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
}

int64_t Stmt::integer(int col) const { return sqlite3_column_int64(stmt_, col); }

bool Stmt::is_null(int col) const {
  return sqlite3_column_type(stmt_, col) == SQLITE_NULL;
}

}  // namespace ahdb
