// util.h — 通用工具：JSON、时间、随机、哈希、密码、字符串
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ah {

// ------------------------------------------------------------------ 时间
// 统一 ISO8601 UTC，毫秒精度：2026-12-10T00:00:00.000Z（与 db/001 的 strftime 一致）
std::string now_iso8601();
std::string iso8601_after(int64_t seconds);
int64_t unix_now();
int64_t mono_ms();

// ------------------------------------------------------------------ 随机 / 编码
std::string random_hex(size_t bytes);
std::string hex_encode(const unsigned char* data, size_t len);
std::vector<unsigned char> hex_decode(const std::string& hex);  // 非法输入返回空
bool const_time_eq(const std::string& a, const std::string& b);
std::string sha256_hex(const std::string& data);

// ------------------------------------------------------------------ 密码（PBKDF2-HMAC-SHA256）
// 存储格式：pbkdf2-sha256$<iterations>$<salt_hex>$<hash_hex>
std::string hash_password(const std::string& password);
bool verify_password(const std::string& password, const std::string& stored);

// ------------------------------------------------------------------ 字符串 / 文件
std::string trim(const std::string& s);
std::string to_lower(std::string s);
bool is_valid_utf8(const std::string& s);
std::string read_file(const std::string& path, bool& ok);

// ------------------------------------------------------------------ JSON
struct Json {
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool bool_value = false;
  double number_value = 0.0;
  std::string string_value;
  std::vector<Json> array_value;
  std::vector<std::pair<std::string, Json>> object_value;

  static Json null();
  static Json boolean(bool v);
  static Json number(double v);
  static Json text(const std::string& v);
  static Json make_array();
  static Json make_object();

  bool is_null() const { return type == Type::Null; }
  bool is_bool() const { return type == Type::Bool; }
  bool is_number() const { return type == Type::Number; }
  bool is_string() const { return type == Type::String; }
  bool is_array() const { return type == Type::Array; }
  bool is_object() const { return type == Type::Object; }

  bool has(const std::string& key) const;
  const Json& at(const std::string& key) const;  // 缺省返回静态 null
  Json& operator[](const std::string& key);      // 仅对 object 有效
  void set(const std::string& key, const Json& value);
  void push(const Json& value);                  // 仅对 array 有效

  std::string get_string(const std::string& key, const std::string& def = "") const;
  double get_number(const std::string& key, double def = 0.0) const;
  bool get_bool(const std::string& key, bool def = false) const;
  std::vector<std::string> get_string_array(const std::string& key) const;

  std::string dump() const;
};

bool parse_json(const std::string& text, Json& out, std::string& err);

}  // namespace ah
