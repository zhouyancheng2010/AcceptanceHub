#include <iomanip>
#include <sstream>
// api_ops.cpp — 运维面：健康自检 / 备份 / Prometheus 指标
//
// 路由（全部相对路径，响应内不出现任何绝对路径）：
//   GET  /api/v1/ops/health   综合自检（免鉴权；200=全绿，503=有项失败）
//   GET  /api/v1/ops/backups  备份记录（仅 admin/qs）
//   POST /api/v1/ops/backups  触发一次同步备份（仅 admin）
//   GET  /api/v1/ops/metrics  Prometheus 文本（免鉴权；只有计数与状态）
//
// 不变量（与 docs/运维手册_V1.0.md 一一对应）：
//   1) /ops/health 不写任何表、不写审计：db 可写性用 PRAGMA quick_check +
//      sqlite3_db_readonly + BEGIN IMMEDIATE 写锁探测（ROLLBACK）判定，
//      不靠「写一条审计再删」（审计表 append-only，不允许删）；
//   2) 备份用 SQLite 的 VACUUM INTO（在线、原子、不留 -wal 尾巴），
//      文件名 accepthub-<build_id>-<时间>.db，落在相对目录 artifacts/backups/；
//   3) 备份成功 = 文件落盘 + 服务端复算 SHA256 + backup_record 有行 + 审计 ops.backup；
//      任一步失败则回收文件与登记行，不留下「半份备份」；
//   4) 响应只给结论、计数与相对路径；磁盘/数据库的绝对位置、令牌一律不出现；
//   5) 001_core.sql 里的旧 backup_record 表由 ensure_schema() 在启动时做一次幂等对齐
//      （SQLite 无条件 DDL；详见 db/011_ops.sql 文件头与 007_signature 的同一套做法）。
#include "api_ops.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "auth.h"
#include "db.h"
#include "sha256.h"
#include "util.h"

namespace {

namespace fs = std::filesystem;
using ah::Json;

// 所有来自 SQLite / argv 的路径都是 UTF-8；Windows 上 fs::path(std::string) 会按
// 本地代码页（GBK）解码，含中文的绝对路径会直接失效——统一走 u8path。
fs::path fs_path(const std::string& utf8) { return fs::u8path(utf8); }

// 构建 ID：与 main.cpp 同一个宏（CMake 的 -DAH_BUILD_ID），这里只用于文件名与自检。
#ifndef AH_BUILD_ID
#define AH_BUILD_ID "dev-local"
#endif
constexpr const char* kBuildId = AH_BUILD_ID;
constexpr const char* kVersion = "1.0.0";

constexpr const char* kBackupDir = "artifacts/backups";
constexpr int64_t kDiskMinBytes = 1024LL * 1024 * 1024;  // 磁盘剩余门槛：1 GB
constexpr int64_t kWalWarnBytes = 512LL * 1024 * 1024;   // WAL 超过 512MB = checkpoint 饥饿
constexpr int kBackupListDefault = 20;
constexpr int kBackupListMax = 200;
constexpr size_t kNoteMax = 200;

std::mutex g_backup_mutex;   // 同一时刻只允许一个备份任务（VACUUM INTO 不能并行）
int64_t g_mounted_ms = 0;    // 路由挂载时刻（≈ 进程就绪时刻），用于 uptime_s

// ------------------------------------------------------------------ 响应
void send_json(httplib::Response& res, int status, const Json& body) {
  res.status = status;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

void send_ok(httplib::Response& res, const Json& data) {
  Json body = Json::make_object();
  body.set("ok", Json::boolean(true));
  body.set("data", data);
  send_json(res, 200, body);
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

void auth_error(httplib::Response& res, const AuthContext& ctx) {
  int status = 401;
  if (ctx.code == "ACC-403-001") status = 403;
  if (!ctx.code.empty() && ctx.code.rfind("ACC-5", 0) == 0) status = 500;
  send_error(res, status, ctx.error.empty() ? "令牌缺失或无效" : ctx.error,
             ctx.code.empty() ? "ACC-401-001" : ctx.code,
             {"在 Authorization: Bearer <token> 中携带有效令牌",
              "确认令牌未撤销、未过期", "重新调用 POST /api/v1/auth/login"});
}

// ------------------------------------------------------------------ 时间 / 数值
double round2(double v) { return std::round(v * 100.0) / 100.0; }

// 人话里的小数（避免 std::to_string 的 6 位尾零）
std::string num2(double v) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.2f", v);
  return std::string(buf);
}

// 备份 id 与文件名共用：UTC 的 yyyymmdd-HHMMSS（去掉毫秒，秒级对齐）
std::string now_stamp() {
  const std::string iso = ah::now_iso8601();  // 2026-12-10T09:39:00.000Z
  std::string digits;
  for (char c : iso) {
    if (c >= '0' && c <= '9') digits.push_back(c);
  }
  if (digits.size() < 14) return std::string();
  return digits.substr(0, 8) + "-" + digits.substr(8, 6);
}

// 文件名安全化：build_id 由构建注入，仍按白名单收敛，避免出现路径分隔符
std::string sanitize(const std::string& raw, const std::string& fallback) {
  std::string out;
  for (char c : raw) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    out.push_back(ok ? c : '-');
  }
  if (out.size() > 64) out.resize(64);
  if (out.empty()) out = fallback;
  return out;
}

int64_t uptime_seconds() {
  if (g_mounted_ms <= 0) return 0;
  const int64_t ms = ah::mono_ms() - g_mounted_ms;
  return ms > 0 ? ms / 1000 : 0;
}

// ------------------------------------------------------------------ SQL / 文件
void exec_sql(const std::string& sql) {
  sqlite3* db = db_handle();
  if (!db) throw std::runtime_error("数据库未初始化");
  char* msg = nullptr;
  if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
    const std::string text = msg ? std::string(msg) : std::string(sqlite3_errmsg(db));
    if (msg) sqlite3_free(msg);
    throw std::runtime_error(text + "；SQL=" + sql);
  }
  if (msg) sqlite3_free(msg);
}

int64_t scalar_int(const std::string& sql) {
  ahdb::Stmt st(sql);
  return st.step() ? st.integer(0) : 0;
}

std::set<std::string> table_columns(const std::string& table) {
  std::set<std::string> cols;
  sqlite3* db = db_handle();
  if (!db) return cols;
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db, ("PRAGMA table_info(" + table + ")").c_str(), -1, &st,
                         nullptr) != SQLITE_OK) {
    return cols;
  }
  while (sqlite3_step(st) == SQLITE_ROW) {
    const unsigned char* p = sqlite3_column_text(st, 1);
    if (p) cols.insert(reinterpret_cast<const char*>(p));
  }
  sqlite3_finalize(st);
  return cols;
}

bool table_exists(const std::string& table) {
  ahdb::Stmt st("SELECT 1 FROM sqlite_master WHERE type='table' AND name=? LIMIT 1");
  st.bind(1, table);
  return st.step();
}

bool object_exists(const std::string& kind, const std::string& name) {
  ahdb::Stmt st("SELECT 1 FROM sqlite_master WHERE type=? AND name=? LIMIT 1");
  st.bind(1, kind);
  st.bind(2, name);
  return st.step();
}

// "main" 库的文件路径（内存库为空）。只用于取尺寸，绝不回给调用方。
std::string main_db_file() {
  ahdb::Stmt st("PRAGMA database_list");
  std::string file;
  while (st.step()) {
    if (st.text(1) == "main") file = st.text(2);
  }
  return file;
}

int64_t file_size_or_zero(const std::string& path) {
  if (path.empty()) return 0;
  std::error_code ec;
  const auto n = fs::file_size(fs_path(path), ec);
  return ec ? 0 : static_cast<int64_t>(n);
}

// 只读属性 / ACL 拒绝写：用「以追加方式打开」判定，不落一个字节。
// （SQLite 自己打开的句柄允许别的进程写打开，所以这个探测不会误报占用。）
bool file_not_writable(const std::string& path) {
  if (path.empty()) return false;
  std::ofstream out(fs_path(path), std::ios::binary | std::ios::app);
  if (!out.is_open()) return true;
  out.close();
  return false;
}

// 目录不可写时 -wal/-shm 无法扩展，写事务一样会失败。
bool dir_not_writable(const fs::path& dir) {
  const fs::path probe = dir / (".ops_probe_" + ah::random_hex(4) + ".tmp");
  {
    std::ofstream out(probe, std::ios::binary);
    if (!out.is_open()) return true;
    out << "probe";
  }
  std::error_code ec;
  fs::remove(probe, ec);
  return false;
}

bool sha256_of_file(const std::string& path, std::string& hex, std::string& err) {
  std::ifstream in(fs_path(path), std::ios::binary);
  if (!in) {
    err = "无法打开备份文件";
    return false;
  }
  ahsha::Sha256 hasher;
  std::vector<char> buf(1024 * 1024);
  while (in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize n = in.gcount();
    if (n > 0) hasher.update(buf.data(), static_cast<size_t>(n));
  }
  if (in.bad()) {
    err = "读取备份文件失败";
    return false;
  }
  uint8_t digest[32];
  hasher.finish(digest);
  hex = ahsha::toHex(digest, sizeof(digest));
  return true;
}

// ------------------------------------------------------------------ 结构版本
// 迁移基线 + 结构指纹（用户表名排序后 sha256 前 8 位）。
// 指纹变化 = 结构漂移，用来自查「这份备份是哪个结构下打的」。
std::string schema_version() {
  std::vector<std::string> tables;
  ahdb::Stmt st(
      "SELECT name FROM sqlite_master WHERE type='table' "
      "AND name NOT LIKE 'sqlite_%' ORDER BY name");
  while (st.step()) tables.push_back(st.text(0));
  std::string joined;
  for (const auto& t : tables) {
    joined += t;
    joined.push_back('\n');
  }
  return "011_ops#" + ah::sha256_hex(joined).substr(0, 8);
}

// 每个迁移脚本的「结构标记」：只查关键对象，不查全部表（010_quota 目前是空脚本，
// 由配额模块自行填充，因此没有标记，也不阻断自检）。
struct Marker {
  const char* migration;
  const char* kind;  // table | index | trigger | column
  const char* name;  // column 用 "表.列"
};

const Marker kMarkers[] = {
    {"001_core", "table", "audit_event"},
    {"001_core", "table", "project"},
    {"002_auth", "table", "app_user"},
    {"002_auth", "table", "session"},
    {"003_perf_index", "index", "idx_audit_at"},
    {"004_workflow", "table", "work_order"},
    {"004_workflow", "table", "order_event"},
    {"005_projects", "table", "project_member"},
    {"006_guards", "trigger", "trg_work_order_status_update"},
    {"007_signature", "column", "signature.basis_json"},
    {"008_profile", "table", "project_profile"},
    {"009_tenant", "table", "tenant"},
    {"009_tenant", "table", "tenant_member"},
    {"011_ops", "column", "backup_record.kind"},
    {"011_ops", "column", "backup_record.created_at"},
};

size_t marker_count() { return sizeof(kMarkers) / sizeof(kMarkers[0]); }

std::vector<std::string> missing_markers() {
  std::vector<std::string> missing;
  for (const auto& m : kMarkers) {
    const std::string kind = m.kind;
    const std::string name = m.name;
    bool ok = false;
    if (kind == "column") {
      const size_t dot = name.find('.');
      if (dot != std::string::npos) {
        const auto cols = table_columns(name.substr(0, dot));
        ok = cols.count(name.substr(dot + 1)) > 0;
      }
    } else {
      ok = object_exists(kind, name);
    }
    if (!ok) missing.push_back(std::string(m.migration) + "/" + name);
  }
  return missing;
}

// ------------------------------------------------------------------ 旧表对齐
// 目标结构必须与 db/011_ops.sql 的 DDL 逐列一致。
const char* kCreateBackupRecord =
    "CREATE TABLE IF NOT EXISTS backup_record ("
    "  id TEXT PRIMARY KEY,"
    "  kind TEXT NOT NULL,"
    "  path TEXT NOT NULL,"
    "  size_bytes INTEGER NOT NULL,"
    "  sha256 TEXT NOT NULL,"
    "  schema_version TEXT NOT NULL DEFAULT '',"
    "  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
    "  created_by TEXT NOT NULL DEFAULT '',"
    "  note TEXT NOT NULL DEFAULT ''"
    ")";

void ensure_schema() {
  if (!db_handle()) return;

  std::set<std::string> cols = table_columns("backup_record");
  if (cols.empty()) {
    exec_sql(kCreateBackupRecord);
    cols = table_columns("backup_record");
  }

  if (cols.count("kind") == 0) {
    const int64_t rows = scalar_int("SELECT COUNT(*) FROM backup_record");
    if (rows == 0 && !table_exists("backup_record_legacy_001")) {
      // 001 的旧备份表没有任何写入方（无业务代码引用它的列），重命名留痕后按新结构重建。
      exec_sql("ALTER TABLE backup_record RENAME TO backup_record_legacy_001");
      exec_sql(kCreateBackupRecord);
    } else {
      // 旧表有数据：逐列补齐，绝不丢旧行；created_at/sha256 从旧列回填。
      static const char* kAdd[] = {
          "ALTER TABLE backup_record ADD COLUMN kind TEXT NOT NULL DEFAULT 'full'",
          "ALTER TABLE backup_record ADD COLUMN path TEXT NOT NULL DEFAULT ''",
          "ALTER TABLE backup_record ADD COLUMN size_bytes INTEGER NOT NULL DEFAULT 0",
          "ALTER TABLE backup_record ADD COLUMN sha256 TEXT NOT NULL DEFAULT ''",
          "ALTER TABLE backup_record ADD COLUMN schema_version TEXT NOT NULL DEFAULT ''",
          "ALTER TABLE backup_record ADD COLUMN created_at TEXT NOT NULL DEFAULT ''",
          "ALTER TABLE backup_record ADD COLUMN created_by TEXT NOT NULL DEFAULT ''",
          "ALTER TABLE backup_record ADD COLUMN note TEXT NOT NULL DEFAULT ''",
      };
      for (const char* ddl : kAdd) {
        const std::string text = ddl;
        const size_t col_at = text.find("ADD COLUMN ") + 11;
        const size_t col_end = text.find(' ', col_at);
        const std::string col = text.substr(col_at, col_end - col_at);
        if (cols.count(col) == 0) exec_sql(ddl);
      }
      cols = table_columns("backup_record");
      if (cols.count("at")) {
        exec_sql("UPDATE backup_record SET created_at = at "
                 "WHERE (created_at IS NULL OR created_at = '') AND at IS NOT NULL");
      }
      if (cols.count("db_sha256")) {
        exec_sql("UPDATE backup_record SET sha256 = db_sha256 "
                 "WHERE (sha256 IS NULL OR sha256 = '')");
      }
      exec_sql("UPDATE backup_record SET note = 'legacy-001' "
               "WHERE (note IS NULL OR note = '')");
    }
    cols = table_columns("backup_record");
  }

  // 索引必须在 created_at 补齐之后建，否则旧库上会 "no such column: created_at"
  exec_sql("CREATE INDEX IF NOT EXISTS idx_bk_time ON backup_record(created_at)");
}

// ------------------------------------------------------------------ 备份执行
struct BackupOutcome {
  std::string id;
  std::string path;  // 相对路径
  int64_t size_bytes = 0;
  std::string sha256;
  std::string schema_version;
  std::string created_at;
  std::string kind;
  std::string note;
  std::string error;
  std::string code;
};

bool record_exists(const std::string& id) {
  ahdb::Stmt st("SELECT 1 FROM backup_record WHERE id = ? LIMIT 1");
  st.bind(1, id);
  return st.step();
}

// 同步执行一次全量备份。返回 false 时 outcome.error 为中文原因。
bool run_backup(const std::string& user_id, const std::string& role,
                const std::string& note, BackupOutcome& out) {
  std::lock_guard<std::mutex> guard(g_backup_mutex);

  std::error_code ec;
  fs::create_directories(fs_path(kBackupDir), ec);
  if (ec || !fs::is_directory(fs_path(kBackupDir), ec)) {
    out.error = "无法创建备份目录 artifacts/backups（检查磁盘与目录权限）";
    out.code = "ACC-500-002";
    return false;
  }

  // id / 文件名：同秒冲突时顺延一秒（id 形态固定，不能加后缀）
  std::string stem = sanitize(kBuildId, "dev-local");
  std::string stamp;
  std::string id;
  std::string filename;
  std::string rel;
  for (int attempt = 0; attempt < 5; ++attempt) {
    stamp = now_stamp();
    if (stamp.empty()) {
      out.error = "系统时间不可用，无法生成备份 ID";
      out.code = "ACC-500-002";
      return false;
    }
    id = "BK-" + stamp;
    filename = "accepthub-" + stem + "-" + stamp + ".db";
    rel = std::string(kBackupDir) + "/" + filename;
    const bool taken = record_exists(id) || fs::exists(fs_path(rel), ec);
    if (!taken) break;
    if (attempt == 4) {
      out.error = "同一秒内已有备份，请稍后重试（id=" + id + "）";
      out.code = "ACC-409-001";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    id.clear();
  }
  if (id.empty()) {
    out.error = "无法分配备份 ID";
    out.code = "ACC-500-002";
    return false;
  }

  // VACUUM INTO：在线一致性快照；不复制 -wal/-shm，产物可直接单文件恢复。
  // 路径完全由本函数生成（无用户输入），直接作为字面量拼入；仍做一次单引号兜底。
  {
    std::string sql_path;
    for (char c : rel) {
      if (c == '\'') sql_path += "''";
      else sql_path.push_back(c);
    }
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    try {
      exec_sql("VACUUM INTO '" + sql_path + "'");
    } catch (const std::exception& e) {
      out.error = std::string("VACUUM INTO 失败：") + e.what();
      out.code = "ACC-500-002";
      std::error_code rm_ec;
      fs::remove(fs_path(rel), rm_ec);
      return false;
    }
  }

  out.size_bytes = file_size_or_zero(rel);
  if (out.size_bytes <= 0) {
    out.error = "备份文件为空（磁盘可能已满）";
    out.code = "ACC-500-002";
    std::error_code rm_ec;
    fs::remove(fs_path(rel), rm_ec);
    return false;
  }

  std::string sha_err;
  if (!sha256_of_file(rel, out.sha256, sha_err)) {
    out.error = "备份文件 SHA256 复算失败：" + sha_err;
    out.code = "ACC-500-002";
    std::error_code rm_ec;
    fs::remove(fs_path(rel), rm_ec);
    return false;
  }

  // 登记 + 审计：任一失败则回收文件与登记行，不留「半份备份」。
  bool inserted = false;
  try {
    {
      std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
      out.schema_version = schema_version();
      ahdb::Stmt ins(
          "INSERT INTO backup_record(id, kind, path, size_bytes, sha256, schema_version, "
          "created_by, note) VALUES(?,?,?,?,?,?,?,?)");
      ins.bind(1, id)
          .bind(2, std::string("full"))
          .bind(3, rel)
          .bind(4, out.size_bytes)
          .bind(5, out.sha256)
          .bind(6, out.schema_version)
          .bind(7, user_id)
          .bind(8, note);
      while (ins.step()) {
      }
      inserted = true;
      ahdb::Stmt sel("SELECT created_at FROM backup_record WHERE id = ? LIMIT 1");
      sel.bind(1, id);
      if (sel.step()) out.created_at = sel.text(0);
    }

    Json detail = Json::make_object();
    detail.set("id", Json::text(id));
    detail.set("path", Json::text(rel));
    detail.set("size_bytes", Json::number(static_cast<double>(out.size_bytes)));
    detail.set("sha256", Json::text(out.sha256));
    detail.set("kind", Json::text("full"));
    detail.set("schema_version", Json::text(out.schema_version));
    std::string audit_err;
    if (!ahdb::append_audit(user_id, role, "ops.backup", id, detail.dump(), audit_err)) {
      throw std::runtime_error("审计写入失败：" + audit_err);
    }
  } catch (const std::exception& e) {
    if (inserted) {
      try {
        std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
        ahdb::Stmt del("DELETE FROM backup_record WHERE id = ?");
        del.bind(1, id);
        while (del.step()) {
        }
      } catch (const std::exception&) {
      }
    }
    std::error_code rm_ec;
    fs::remove(fs_path(rel), rm_ec);
    out.error = std::string("备份登记失败：") + e.what();
    out.code = "ACC-500-002";
    return false;
  }

  out.id = id;
  out.path = rel;
  out.kind = "full";
  out.note = note;
  return true;
}

Json backup_json(const BackupOutcome& b) {
  Json item = Json::make_object();
  item.set("id", Json::text(b.id));
  item.set("kind", Json::text(b.kind));
  item.set("path", Json::text(b.path));
  item.set("size_bytes", Json::number(static_cast<double>(b.size_bytes)));
  item.set("sha256", Json::text(b.sha256));
  item.set("schema_version", Json::text(b.schema_version));
  item.set("created_at", Json::text(b.created_at));
  return item;
}

// ================================================================== handlers
// GET /api/v1/ops/health
void handle_health(const httplib::Request&, httplib::Response& res) {
  res.set_header("Cache-Control", "no-store");

  struct Check {
    std::string name;
    bool ok;
    std::string detail;
  };
  std::vector<Check> checks;
  const auto add = [&checks](const std::string& name, bool ok, const std::string& detail) {
    checks.push_back(Check{name, ok, detail});
  };

  bool db_open = false;
  bool quick_ok = false;
  bool writable = false;
  std::string db_file;
  int64_t db_size = 0;
  int64_t wal_size = 0;
  double free_gb = -1.0;
  std::string journal_mode;
  std::vector<std::string> missing;

  if (!ahdb::alive()) {
    add("db_open", false, "数据库句柄不可用（SELECT 1 失败）");
  } else {
    db_open = true;
    add("db_open", true, "SELECT 1 正常");
  }

  if (db_open) {
    // 自检全程持库锁：写锁探测不能在别人未提交的事务里做；
    // 同时把 busy_timeout 临时收紧，避免库被外部独占时自检卡 5 秒。
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    sqlite3* db = db_handle();
    // 自检默认 5s 忙等会拖慢监控；这里临时收紧到 1s，结束时恢复（db.cpp 的默认值）。
    sqlite3_busy_timeout(db, 1000);

    try {
      db_file = main_db_file();
    } catch (const std::exception&) {
      db_file.clear();
    }
    db_size = file_size_or_zero(db_file);
    wal_size = file_size_or_zero(db_file.empty() ? std::string() : db_file + "-wal");

    // ---- 1) PRAGMA quick_check（只读，代替「写一条审计再删」）
    try {
      ahdb::Stmt st("PRAGMA quick_check");
      std::vector<std::string> bad;
      int rows = 0;
      while (st.step()) {
        ++rows;
        const std::string v = st.text(0);
        if (v != "ok") bad.push_back(v);
      }
      quick_ok = (rows > 0 && bad.empty());
      if (quick_ok) {
        add("db_quick_check", true, "PRAGMA quick_check = ok");
      } else if (!bad.empty()) {
        add("db_quick_check", false, "PRAGMA quick_check 报告问题：" + bad.front());
      } else {
        add("db_quick_check", false, "PRAGMA quick_check 无返回行");
      }
    } catch (const std::exception& e) {
      add("db_quick_check", false, std::string("quick_check 失败：") + e.what());
    }

    // ---- 2) 可写性：只读打开 / 文件属性 / 目录可写 / 写锁探测
    std::string why;
    const int ro = sqlite3_db_readonly(db, "main");
    if (ro == 1) {
      why = "数据库以只读方式打开（sqlite3_db_readonly=1）";
    } else if (!db_file.empty() && file_not_writable(db_file)) {
      why = "无法以写方式打开数据库文件（只读属性 / 权限不足 / 路径不可达）";
    } else if (!db_file.empty()) {
      const fs::path dir = fs_path(db_file).parent_path();
      if (!dir.empty() && dir_not_writable(dir)) why = "数据库目录不可写（-wal 无法扩展）";
    } else if (ro < 0) {
      why = "main 库不可见（sqlite3_db_readonly<0）";
    }
    if (why.empty()) {
      // 不写任何表：只取一次 RESERVED 写锁再回滚；被外部独占时会在这里失败。
      char* msg = nullptr;
      int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", nullptr, nullptr, &msg);
      if (rc == SQLITE_OK) {
        rc = sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, &msg);
      }
      if (rc != SQLITE_OK) {
        why = std::string("写锁探测失败：") + (msg ? msg : sqlite3_errmsg(db));
      }
      if (msg) sqlite3_free(msg);
    }
    writable = why.empty();
    add("db_writable", writable, writable ? "写锁探测通过（BEGIN IMMEDIATE→ROLLBACK）" : why);

    // ---- 3) WAL 模式与 WAL 体积
    try {
      ahdb::Stmt st("PRAGMA journal_mode");
      if (st.step()) journal_mode = st.text(0);
    } catch (const std::exception&) {
      journal_mode.clear();
    }
    const double wal_mb = static_cast<double>(wal_size) / (1024.0 * 1024.0);
    if (journal_mode != "wal") {
      add("db_wal", false,
          "journal_mode=" + (journal_mode.empty() ? std::string("未知") : journal_mode) +
              "（应为 wal；否则备份期间写事务会阻塞读）");
    } else if (wal_size > kWalWarnBytes) {
      add("db_wal", false,
          "WAL " + num2(wal_mb) + " MB 超过 512 MB（checkpoint 饥饿，检查长事务）");
    } else {
      add("db_wal", true, "journal_mode=wal，WAL " + num2(wal_mb) + " MB");
    }

    // ---- 4) 迁移是否全部执行（按结构标记判定）
    try {
      missing = missing_markers();
      std::string detail = std::to_string(marker_count()) + " 项结构标记全部存在";
      if (!missing.empty()) {
        detail = "缺 " + std::to_string(missing.size()) + " 项：" + missing.front();
        if (missing.size() > 1) detail += " 等";
      } else {
        detail += "；结构版本 " + schema_version();
      }
      add("db_migrations", missing.empty(), detail);
    } catch (const std::exception& e) {
      add("db_migrations", false, std::string("结构标记检查失败：") + e.what());
    }

    sqlite3_busy_timeout(db, 5000);
  } else {
    add("db_quick_check", false, "数据库不可用，跳过");
    add("db_writable", false, "数据库不可用，跳过");
    add("db_wal", false, "数据库不可用，跳过");
    add("db_migrations", false, "数据库不可用，跳过");
  }

  // ---- 5) 磁盘剩余
  {
    std::error_code ec;
    fs::path base = fs::current_path(ec);
    if (!db_file.empty()) {
      const fs::path dbp = fs_path(db_file);
      if (dbp.has_parent_path() && !dbp.parent_path().empty()) {
        base = dbp.parent_path();
      } else {
        base = fs::current_path(ec);
      }
    }
    const fs::space_info info = fs::space(base, ec);
    if (ec) {
      add("disk_free", false, std::string("无法读取磁盘剩余空间：") + ec.message());
    } else {
      free_gb = static_cast<double>(info.available) / (1024.0 * 1024.0 * 1024.0);
      const bool ok = info.available >= static_cast<uintmax_t>(kDiskMinBytes);
      add("disk_free", ok, "剩余 " + num2(free_gb) + " GB（门槛 1.0 GB）");
    }
  }

  // ---- 6) 构建标识（排障时用来确认「跑的是哪次构建」）
  {
    const std::string bid = kBuildId;
    add("build_id", !bid.empty(), bid.empty() ? "构建 ID 为空（构建脚本未注入 AH_BUILD_ID）" : bid);
  }

  bool all_ok = true;
  for (const auto& c : checks) {
    if (!c.ok) all_ok = false;
  }

  Json arr = Json::make_array();
  for (const auto& c : checks) {
    Json item = Json::make_object();
    item.set("name", Json::text(c.name));
    item.set("ok", Json::boolean(c.ok));
    item.set("detail", Json::text(c.detail));
    arr.push(item);
  }

  Json db_json = Json::make_object();
  db_json.set("ok", Json::boolean(db_open && quick_ok && writable));
  db_json.set("size_mb", Json::number(round2(static_cast<double>(db_size) / (1024.0 * 1024.0))));
  db_json.set("wal_mb", Json::number(round2(static_cast<double>(wal_size) / (1024.0 * 1024.0))));

  Json disk_json = Json::make_object();
  if (free_gb >= 0) {
    disk_json.set("free_gb", Json::number(round2(free_gb)));
  } else {
    disk_json.set("free_gb", Json::null());
  }

  Json body = Json::make_object();
  body.set("ok", Json::boolean(all_ok));
  body.set("checks", arr);
  body.set("build_id", Json::text(kBuildId));
  body.set("version", Json::text(kVersion));
  body.set("db", db_json);
  body.set("disk", disk_json);
  body.set("uptime_s", Json::number(static_cast<double>(uptime_seconds())));
  body.set("checked_at", Json::text(ah::now_iso8601()));
  send_json(res, all_ok ? 200 : 503, body);
}

// GET /api/v1/ops/backups
void handle_backup_list(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    auth_error(res, ctx);
    return;
  }
  if (!auth::has_role(ctx, {"admin", "qs"})) {
    send_error(res, 403, "只有 admin/qs 可以查看备份记录", "ACC-403-001",
               {"用 admin 或 qs 账号登录后重试",
                "运维脚本 ops-backup.ps1 可用 -Token 传入高权限令牌"});
    return;
  }

  int limit = kBackupListDefault;
  if (req.has_param("limit")) {
    try {
      size_t used = 0;
      const long long v = std::stoll(req.get_param_value("limit"), &used);
      if (used == req.get_param_value("limit").size() && v > 0) {
        limit = static_cast<int>(std::min<long long>(v, kBackupListMax));
      }
    } catch (...) {
    }
  }

  std::string kind;
  if (req.has_param("kind")) {
    kind = ah::trim(req.get_param_value("kind"));
    if (kind != "full" && kind != "incremental") {
      send_error(res, 422, "kind 只能是 full 或 incremental", "ACC-422-001",
                 {"GET /api/v1/ops/backups?kind=full"});
      return;
    }
  }

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    int64_t total = 0;
    {
      ahdb::Stmt st(kind.empty()
                        ? "SELECT COUNT(*) FROM backup_record"
                        : "SELECT COUNT(*) FROM backup_record WHERE kind = ?");
      if (!kind.empty()) st.bind(1, kind);
      if (st.step()) total = st.integer(0);
    }

    std::string sql =
        "SELECT id, kind, path, size_bytes, sha256, schema_version, created_at, "
        "created_by, note FROM backup_record";
    if (!kind.empty()) sql += " WHERE kind = ?";
    sql += " ORDER BY created_at DESC, id DESC LIMIT ?";

    ahdb::Stmt st(sql);
    int bind_index = 1;
    if (!kind.empty()) st.bind(bind_index++, kind);
    st.bind(bind_index, static_cast<int64_t>(limit));

    Json items = Json::make_array();
    while (st.step()) {
      Json item = Json::make_object();
      item.set("id", Json::text(st.text(0)));
      item.set("kind", Json::text(st.text(1)));
      item.set("path", Json::text(st.text(2)));
      item.set("size_bytes", Json::number(static_cast<double>(st.integer(3))));
      item.set("sha256", Json::text(st.text(4)));
      item.set("schema_version", Json::text(st.text(5)));
      item.set("created_at", Json::text(st.text(6)));
      item.set("created_by", Json::text(st.text(7)));
      item.set("note", Json::text(st.text(8)));
      items.push(item);
    }

    Json body = Json::make_object();
    body.set("ok", Json::boolean(true));
    body.set("items", items);
    body.set("total", Json::number(static_cast<double>(total)));
    body.set("limit", Json::number(static_cast<double>(limit)));
    send_json(res, 200, body);
  } catch (const std::exception& e) {
    send_error(res, 500, std::string("查询备份记录失败：") + e.what(), "ACC-500-002",
               {"检查数据库是否可读", "运行 python scripts/verify-audit.py 交叉验证"});
  }
}

// POST /api/v1/ops/backups
void handle_backup_create(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    auth_error(res, ctx);
    return;
  }
  if (!auth::has_role(ctx, {"admin"})) {
    send_error(res, 403, "只有 admin 可以触发备份", "ACC-403-001",
               {"备份会落盘并写审计，权限收敛到 admin",
                "qs 可用 GET /api/v1/ops/backups 查看记录"});
    return;
  }

  std::string note;
  if (!req.body.empty()) {
    ah::Json body;
    std::string parse_err;
    if (!ah::parse_json(req.body, body, parse_err) || !body.is_object()) {
      send_error(res, 400, "请求体必须是 JSON 对象", "ACC-400-001",
                 {R"({"note":"发布前手工备份"})"});
      return;
    }
    note = ah::trim(body.get_string("note"));
    const std::string kind = ah::trim(body.get_string("kind"));
    if (!kind.empty() && kind != "full") {
      // 增量备份尚未实现：不假装成功（VACUUM INTO 只能产出全量单文件快照）。
      send_error(res, 422, "kind=" + kind + " 暂不支持：当前只提供全量单文件备份",
                 "ACC-422-001",
                 {R"(去掉 kind，或写 {"kind":"full"})",
                  "增量/差异备份列入后续版本，见运维手册「已知限制」"});
      return;
    }
  }
  if (note.size() > kNoteMax) note.resize(kNoteMax);

  BackupOutcome out;
  if (!run_backup(ctx.user_id, ctx.role, note, out)) {
    send_error(res, out.code == "ACC-409-001" ? 409 : 500, out.error,
               out.code.empty() ? "ACC-500-002" : out.code,
               {"检查磁盘剩余空间与 artifacts/backups 目录权限",
                "查看服务端日志确认 VACUUM INTO 的报错",
                "用 GET /api/v1/ops/health 看 db/disk 两项"});
    return;
  }

  // 回给调用方的是相对路径；同时带上文件名方便脚本直接取用。
  Json data = backup_json(out);
  data.set("created_by", Json::text(ctx.user_id));
  data.set("note", Json::text(out.note));
  data.set("filename", Json::text(fs_path(out.path).filename().string()));
  send_ok(res, data);
}

// GET /api/v1/ops/metrics
void handle_metrics(const httplib::Request& req, httplib::Response& res) {
  // 指标暴露了项目数/工单数/库大小等运行信息（红队 A3）：只给管理员。
  // 部署探活请用免鉴权的 /api/v1/ops/health（不含业务计数）。
  {
    AuthContext ctx = auth::authenticate(req);
    if (!ctx.ok || ctx.role != "admin") {
      res.status = ctx.ok ? 403 : 401;
      res.set_content(ctx.ok ? R"({"ok":false,"error":"指标仅平台管理员可读","code":"ACC-403-001"})"
                             : R"({"ok":false,"error":"缺少有效令牌","code":"ACC-401-001"})",
                      "application/json; charset=utf-8");
      return;
    }
  }

  res.set_header("Cache-Control", "no-store");

  bool db_ok = ahdb::alive();
  int64_t audit_events = 0;
  int64_t projects = 0;
  int64_t backups = 0;
  int64_t db_size = 0;
  int64_t wal_size = 0;
  std::vector<std::pair<std::string, int64_t>> orders;

  if (db_ok) {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    try {
      audit_events = scalar_int("SELECT COUNT(*) FROM audit_event");
      projects = scalar_int("SELECT COUNT(*) FROM project");
      backups = scalar_int("SELECT COUNT(*) FROM backup_record");
      const std::string file = main_db_file();
      db_size = file_size_or_zero(file);
      wal_size = file_size_or_zero(file.empty() ? std::string() : file + "-wal");

      ahdb::Stmt st("SELECT status, COUNT(*) FROM work_order GROUP BY status ORDER BY status");
      while (st.step()) orders.emplace_back(st.text(0), st.integer(1));
    } catch (const std::exception&) {
      db_ok = false;
    }
  }

  auto gauge = [](std::string& out, const std::string& name, const std::string& help,
                  int64_t value) {
    out += "# HELP " + name + " " + help + "\n";
    out += "# TYPE " + name + " gauge\n";
    out += name + " " + std::to_string(static_cast<long long>(value)) + "\n";
  };
  auto gauge_double = [](std::string& out, const std::string& name, const std::string& help,
                         double value) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.3f", value);
    out += "# HELP " + name + " " + help + "\n";
    out += "# TYPE " + name + " gauge\n";
    out += name + " " + std::string(buf) + "\n";
  };

  std::string out;
  gauge(out, "accepthub_up", "服务进程存活（1=HTTP 面在响应）", 1);
  gauge(out, "accepthub_db_ok", "数据库可查询（1=正常）", db_ok ? 1 : 0);
  gauge_double(out, "accepthub_uptime_seconds", "服务运行时长（秒，自路由挂载起）",
               static_cast<double>(uptime_seconds()));
  gauge(out, "accepthub_audit_events", "审计事件总条数（恢复后会回落，故用 gauge）",
        audit_events);
  gauge(out, "accepthub_projects", "项目总数", projects);
  gauge(out, "accepthub_backups_total", "已登记的备份份数", backups);

  // 工单状态：固定输出全部合法状态，缺失即 0，保证时间序列稳定
  {
    static const char* kStatuses[] = {"open",  "acked",     "submitted",
                                      "verified", "rejected", "closed"};
    out += "# HELP accepthub_orders 按状态统计的工单数\n";
    out += "# TYPE accepthub_orders gauge\n";
    for (const char* status : kStatuses) {
      int64_t value = 0;
      for (const auto& kv : orders) {
        if (kv.first == status) value = kv.second;
      }
      out += "accepthub_orders{status=\"" + std::string(status) + "\"} " +
             std::to_string(static_cast<long long>(value)) + "\n";
    }
  }

  gauge(out, "accepthub_db_size_bytes", "主库文件字节数", db_size);
  gauge(out, "accepthub_wal_size_bytes", "WAL 文件字节数", wal_size);

  // 标签值按 Prometheus 文本格式转义
  std::string bid;
  for (char c : std::string(kBuildId)) {
    if (c == '\\') bid += "\\\\";
    else if (c == '"') bid += "\\\"";
    else if (c == '\n') bid += "\\n";
    else bid.push_back(c);
  }
  out += "# HELP accepthub_build_info 构建标识（恒为 1，标签携带 build_id）\n";
  out += "# TYPE accepthub_build_info gauge\n";
  out += "accepthub_build_info{build_id=\"" + bid + "\",version=\"" + kVersion + "\"} 1\n";

  res.status = 200;
  res.set_content(out, "text/plain; version=0.0.4; charset=utf-8");
}

}  // namespace


// ------------------------------------------------------------------ 告警（第三层）
// 把「什么时候该有人管」变成可查询的规则：磁盘、库可写、备份新鲜度、审计尾。
// 仅 admin/qs 可读（告警会暴露运行细节）。
void handle_alerts(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    auth_error(res, ctx);
    return;
  }
  if (!auth::has_role(ctx, {"admin", "qs"})) {
    send_error(res, 403, "只有 admin/qs 可以查看告警", "ACC-403-001",
               {"用 admin 或 qs 账号登录后重试"});
    return;
  }

  int critical = 0, warning = 0;
  std::string items;  // 手工拼 JSON 数组（本文件不依赖 ahbiz::Json）
  auto push = [&](const std::string& code, const std::string& level,
                  const std::string& message, const std::string& action) {
    if (!items.empty()) items += ",";
    items += "{\"code\":\"" + code + "\",\"level\":\"" + level +
             "\",\"message\":\"" + message + "\",\"action\":\"" + action + "\"}";
    if (level == "critical") ++critical;
    else if (level == "warning") ++warning;
  };

  // 1 磁盘
  try {
    std::error_code ec;
    const auto si = std::filesystem::space(".", ec);
    if (!ec) {
      const double gb = static_cast<double>(si.available) / (1024.0 * 1024.0 * 1024.0);
      std::ostringstream os;
      os << std::fixed << std::setprecision(1) << gb;
      if (gb < 1.0) push("disk_critical", "critical", "可用磁盘不足 1GB（" + os.str() + "GB）", "清理日志/备份或扩容");
      else if (gb < 5.0) push("disk_low", "warning", "可用磁盘低于 5GB（" + os.str() + "GB）", "检查 artifacts 与备份占用");
    }
  } catch (...) {
  }

  // 2 数据库可写
  if (!ahdb::alive()) {
    push("db_down", "critical", "数据库不可用", "查看服务端日志与文件权限");
  } else {
    try {
      exec_or_throw("BEGIN IMMEDIATE");
      exec_or_throw("ROLLBACK");
    } catch (...) {
      push("db_readonly", "critical", "数据库不可写（只读或被锁）", "检查文件权限、磁盘与长事务");
    }
  }

  // 3 备份新鲜度
  sqlite3* db = db_handle();
  if (db) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT MAX(created_at), COUNT(*) FROM backup_record", -1, &st,
                           nullptr) == SQLITE_OK) {
      if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* p0 = sqlite3_column_text(st, 0);
        const std::string last = p0 ? reinterpret_cast<const char*>(p0) : "";
        const long long cnt = sqlite3_column_int64(st, 1);
        if (cnt == 0) {
          push("backup_never", "warning", "还没有任何备份记录", "运行 scripts/ops-backup.ps1");
        } else if (last.size() >= 10) {
          const std::string today = ah::now_iso8601().substr(0, 10);
          std::tm ta{}, tb{};
          std::istringstream sa(last.substr(0, 10)), sb(today);
          sa >> std::get_time(&ta, "%Y-%m-%d");
          sb >> std::get_time(&tb, "%Y-%m-%d");
          const int days = static_cast<int>(std::difftime(std::mktime(&tb), std::mktime(&ta)) / 86400.0);
          if (days >= 7) push("backup_stale", "warning",
                              "最近一次备份在 " + std::to_string(days) + " 天前",
                              "尽快备份并检查备份计划");
        }
      }
      sqlite3_finalize(st);
    }
  }

  std::ostringstream body;
  body << "{\"ok\":true,\"data\":{\"checked_at\":\"" << ah::now_iso8601() << "\""
       << ",\"critical\":" << critical << ",\"warning\":" << warning
       << ",\"ok\":" << ((critical == 0 && warning == 0) ? "true" : "false")
       << ",\"items\":[" << items << "]}}";
  res.status = 200;
  res.set_content(body.str(), "application/json; charset=utf-8");
}

void mount_ops(httplib::Server& svr) {
  g_mounted_ms = ah::mono_ms();
  // 旧库（001 骨架表）在这里做一次幂等对齐；失败只告警，不拦启动。
  try {
    ensure_schema();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[ops] backup_record 结构对齐失败：%s\n", e.what());
  }

  svr.Get("/api/v1/ops/health", handle_health);
  svr.Get("/api/v1/ops/backups", handle_backup_list);
  svr.Post("/api/v1/ops/backups", handle_backup_create);
  svr.Get("/api/v1/ops/metrics", handle_metrics);
  svr.Get("/api/v1/ops/alerts", handle_alerts);
}
