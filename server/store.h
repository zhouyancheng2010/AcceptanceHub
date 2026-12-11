// store.h — D1 业务 API 的 SQL 访问层 + 轻量 JSON/HTTP 公共设施
//
// 说明：
//   * 本文件只被 api_orders / api_intake / api_evidence / api_review 使用；
//     不依赖具体鉴权实现（Actor 由各 api_*.cpp 从 AuthContext 转换）。
//   * 所有 SQL 都在 store.cpp；本头文件不内联任何表名/列名。
//   * JSON 为自研最小实现（无第三方依赖），供请求解析与响应序列化。
//   * 命名空间用 ahbiz，避免与骨架 util.h 的 ah::Json 冲突。
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "third_party/httplib.h"

namespace ahbiz {

// ------------------------------------------------------------------ JSON
class Json {
 public:
  enum class Type { Null, Bool, Int, Real, String, Array, Object };

  Json() : type_(Type::Null) {}
  Json(std::nullptr_t) : type_(Type::Null) {}
  explicit Json(bool v) : type_(Type::Bool), bool_(v) {}
  explicit Json(int v) : type_(Type::Int), int_(v) {}
  explicit Json(int64_t v) : type_(Type::Int), int_(v) {}
  explicit Json(double v) : type_(Type::Real), real_(v) {}
  Json(const char* v) : type_(Type::String), str_(v ? v : "") {}
  Json(const std::string& v) : type_(Type::String), str_(v) {}
  Json(std::string&& v) : type_(Type::String), str_(std::move(v)) {}

  static Json array() {
    Json j;
    j.type_ = Type::Array;
    return j;
  }
  static Json object() {
    Json j;
    j.type_ = Type::Object;
    return j;
  }

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_number() const { return type_ == Type::Int || type_ == Type::Real; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  bool as_bool(bool def = false) const {
    if (type_ == Type::Bool) return bool_;
    if (type_ == Type::Int) return int_ != 0;
    return def;
  }
  int64_t as_int(int64_t def = 0) const {
    if (type_ == Type::Int) return int_;
    if (type_ == Type::Real) return static_cast<int64_t>(real_);
    if (type_ == Type::Bool) return bool_ ? 1 : 0;
    if (type_ == Type::String) {
      try {
        return static_cast<int64_t>(std::stoll(str_));
      } catch (...) {
        return def;
      }
    }
    return def;
  }
  double as_double(double def = 0.0) const {
    if (type_ == Type::Real) return real_;
    if (type_ == Type::Int) return static_cast<double>(int_);
    if (type_ == Type::String) {
      try {
        return std::stod(str_);
      } catch (...) {
        return def;
      }
    }
    return def;
  }
  const std::string& as_string() const {
    static const std::string kEmpty;
    return type_ == Type::String ? str_ : kEmpty;
  }
  std::string string_or(const std::string& def) const {
    return type_ == Type::String ? str_ : def;
  }

  size_t size() const {
    if (type_ == Type::Array) return arr_.size();
    if (type_ == Type::Object) return obj_.size();
    return 0;
  }

  bool contains(const std::string& key) const { return find(key) != nullptr; }
  const Json* find(const std::string& key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& kv : obj_) {
      if (kv.first == key) return &kv.second;
    }
    return nullptr;
  }
  Json* find(const std::string& key) {
    if (type_ != Type::Object) return nullptr;
    for (auto& kv : obj_) {
      if (kv.first == key) return &kv.second;
    }
    return nullptr;
  }

  Json& operator[](const std::string& key) {
    if (type_ != Type::Object) {
      type_ = Type::Object;
      obj_.clear();
    }
    if (Json* p = find(key)) return *p;
    obj_.emplace_back(key, Json());
    return obj_.back().second;
  }
  const Json& operator[](const std::string& key) const {
    if (const Json* p = find(key)) return *p;
    static const Json kNull;
    return kNull;
  }

  void set(const std::string& key, Json value) {
    if (type_ != Type::Object) {
      type_ = Type::Object;
      obj_.clear();
    }
    if (Json* p = find(key)) {
      *p = std::move(value);
    } else {
      obj_.emplace_back(key, std::move(value));
    }
  }

  void push_back(Json value) {
    if (type_ != Type::Array) {
      type_ = Type::Array;
      arr_.clear();
    }
    arr_.push_back(std::move(value));
  }
  const Json& at(size_t i) const {
    static const Json kNull;
    return (type_ == Type::Array && i < arr_.size()) ? arr_[i] : kNull;
  }
  const std::vector<Json>& items() const { return arr_; }

  std::string dump() const;
  static bool parse(const std::string& text, Json& out, std::string& error,
                    size_t max_depth = 64);

 private:
  Type type_;
  bool bool_ = false;
  int64_t int_ = 0;
  double real_ = 0.0;
  std::string str_;
  std::vector<Json> arr_;
  std::vector<std::pair<std::string, Json>> obj_;
};

// ------------------------------------------------------------------ 错误/主体
struct Error {
  int status = 500;
  std::string code = "ACC-500-001";
  std::string message = "服务内部错误";
  std::vector<std::string> fixes;
};

Error make_error(int status, std::string code, std::string message,
                 std::vector<std::string> fixes = {});

struct Actor {
  std::string user_id;
  std::string role;
  std::string token_id;
  std::string tenant_id;              // 当前租户（缺省 T-DEFAULT）
  std::vector<std::string> projects;
};

bool in_project(const Actor& actor, const std::string& project_id);
int auth_status(const std::string& code);

// ------------------------------------------------------------------ 通用校验
bool is_hex64(const std::string& s);
bool is_blank(const std::string& s);
std::string trim_copy(const std::string& s);
std::string to_lower_ascii(std::string s);
bool parse_int64(const std::string& s, int64_t& out);
std::string base64_encode(const std::string& raw);
bool base64_decode(const std::string& text, std::string& raw);

// ------------------------------------------------------------------ Store
class Store {
 public:
  static Store& get();

  // 工单
  bool list_orders(const Actor& actor, const Json& query, Json& data, Error& error);
  bool get_order(const Actor& actor, const std::string& id, Json& data, Error& error);
  bool create_order(const Actor& actor, const Json& body, Json& data, Error& error);
  bool order_action(const Actor& actor, const std::string& id,
                    const std::string& action, const Json& body, Json& data,
                    Error& error);

  // 交接单
  bool list_handovers(const Actor& actor, const Json& query, Json& data, Error& error);
  bool create_handover(const Actor& actor, const Json& body, Json& data, Error& error);
  bool ack_handover(const Actor& actor, const std::string& id, const Json& body,
                    Json& data, Error& error);

  // 测试资料
  bool list_cases(const Actor& actor, const Json& query, Json& data, Error& error);
  bool create_case(const Actor& actor, const Json& body, Json& data, Error& error);
  bool import_cases(const Actor& actor, const std::string& project,
                    const Json& items, Json& data, Error& error);
  bool list_envs(const Actor& actor, const Json& query, Json& data, Error& error);
  bool create_env(const Actor& actor, const Json& body, Json& data, Error& error);
  bool list_runs(const Actor& actor, const Json& query, Json& data, Error& error);
  bool create_run(const Actor& actor, const Json& body, Json& data, Error& error);

  // 证据
  bool upload_evidence(const Actor& actor, const std::string& project,
                       const std::string& candidate, const std::string& target,
                       const std::string& filename, const std::string& content_type,
                       const std::string& content, const std::string& declared_sha,
                       Json& data, Error& error);
  // 证据 target 存在性（工单 WO-… 或缺口 F-…），供上传前校验（BB5-F04）
  bool target_exists(const std::string& target);

  bool get_evidence(const Actor& actor, const std::string& id, Json& data, Error& error);
  bool evidence_content(const Actor& actor, const std::string& id, std::string& bytes,
                        std::string& mime, std::string& filename, std::string& sha256,
                        Error& error);
  bool verify_evidence(const Actor& actor, const std::string& id, Json& data,
                       Error& error);

  // 复核
  bool list_reviews(const Actor& actor, const Json& query, Json& data, Error& error);
  bool create_review(const Actor& actor, const Json& body, Json& data, Error& error);

 private:
  Store() = default;
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
};

// ------------------------------------------------------------------ HTTP 辅助
void respond_ok(httplib::Response& res, const Json& data);
void respond_error(httplib::Response& res, const Error& error);
bool read_json_body(const httplib::Request& req, Json& body, Error& error);
bool read_json_any(const httplib::Request& req, Json& value, Error& error);
std::string query_param(const httplib::Request& req, const std::string& name,
                        const std::string& def = "");
Json query_to_json(const httplib::Request& req,
                   const std::vector<std::string>& names);
Actor actor_from(const std::string& user_id, const std::string& role,
                 const std::string& token_id,
                 const std::vector<std::string>& projects);

}  // namespace ahbiz
