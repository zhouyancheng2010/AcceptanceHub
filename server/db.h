// db.h — 数据库接口（D1 骨架）
//
// 对外契约（业务 agent 依赖，勿改签名）：
//   sqlite3* db_handle();                       // 已初始化（WAL、foreign_keys=ON）
//   void exec_or_throw(const std::string& sql); // 建表/迁移用
//
// 初始化由 main 在监听端口前完成；db_handle() 在初始化前返回 nullptr。
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <sqlite3.h>

sqlite3* db_handle();                       // 已初始化（WAL、foreign_keys=ON）
void exec_or_throw(const std::string& sql); // 建表/迁移用

// ------------------------------------------------------------------ D1 内部辅助
namespace ahdb {

// 进程内可重入锁：审计哈希链必须串行；业务多语句事务也建议持锁。
std::recursive_mutex& mutex();

// 打开数据库（幂等）。path 为运行时路径，不做任何绝对路径假设。
bool open(const std::string& path, std::string& err);
void close();
bool alive();

// 依次执行迁移脚本（目录 + 文件名列表），返回实际执行的脚本名。
bool migrate(const std::string& db_dir, const std::vector<std::string>& files,
             std::vector<std::string>& applied, std::string& err);

// 追加一条审计（复用 001 的 prev_hash + hash 链）；内部加锁。
bool append_audit(const std::string& actor, const std::string& role,
                  const std::string& action, const std::string& target,
                  const std::string& detail, std::string& err);

// 轻量预编译语句包装（业务可选）。失败抛 std::runtime_error。
class Stmt {
 public:
  explicit Stmt(const std::string& sql);
  ~Stmt();
  Stmt(const Stmt&) = delete;
  Stmt& operator=(const Stmt&) = delete;

  Stmt& bind(int index, const std::string& value);
  Stmt& bind(int index, int64_t value);
  Stmt& bind_null(int index);

  bool step();  // true=有行；false=完成；错误抛 std::runtime_error
  std::string text(int col) const;
  int64_t integer(int col) const;
  bool is_null(int col) const;
  sqlite3_stmt* raw() const { return stmt_; }

 private:
  sqlite3_stmt* stmt_ = nullptr;
};

}  // namespace ahdb
