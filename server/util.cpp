// util.cpp — 通用工具实现（JSON 解析/序列化、时间、随机、PBKDF2 密码）
#include "util.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>

#include "sha256.h"

#ifndef _WIN32
#include <sys/random.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace ah {

// ================================================================== 时间
namespace {
constexpr int kPasswordIterations = 100000;

std::string format_iso8601(int64_t epoch_ms) {
  time_t secs = static_cast<time_t>(epoch_ms / 1000);
  int64_t ms = epoch_ms % 1000;
  if (ms < 0) {
    ms += 1000;
    secs -= 1;
  }
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &secs);
#else
  gmtime_r(&secs, &tm);
#endif
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900,
                tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                static_cast<int>(ms));
  return std::string(buf);
}
}  // namespace

std::string now_iso8601() {
  return format_iso8601(static_cast<int64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count()));
}

std::string iso8601_after(int64_t seconds) {
  return format_iso8601(static_cast<int64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count()) +
                        seconds * 1000);
}

int64_t unix_now() {
  return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count());
}

int64_t mono_ms() {
  return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count());
}

// ================================================================== 随机 / 编码
std::string random_hex(size_t bytes) {
  std::vector<unsigned char> buf(bytes);
#ifdef _WIN32
  NTSTATUS st = BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()),
                                BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  if (st < 0) {
    std::random_device rd;
    for (auto& b : buf) b = static_cast<unsigned char>(rd() & 0xff);
  }
#else
  bool ok = (getrandom(buf.data(), buf.size(), 0) == static_cast<ssize_t>(buf.size()));
  if (!ok) {
    std::random_device rd;
    for (auto& b : buf) b = static_cast<unsigned char>(rd() & 0xff);
  }
#endif
  return hex_encode(buf.data(), buf.size());
}

std::string hex_encode(const unsigned char* data, size_t len) {
  static const char* digits = "0123456789abcdef";
  std::string s(len * 2, '0');
  for (size_t i = 0; i < len; ++i) {
    s[i * 2] = digits[data[i] >> 4];
    s[i * 2 + 1] = digits[data[i] & 0x0f];
  }
  return s;
}

std::vector<unsigned char> hex_decode(const std::string& hex) {
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  if (hex.size() % 2 != 0) return {};
  std::vector<unsigned char> out;
  out.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = val(hex[i]);
    int lo = val(hex[i + 1]);
    if (hi < 0 || lo < 0) return {};
    out.push_back(static_cast<unsigned char>((hi << 4) | lo));
  }
  return out;
}

bool const_time_eq(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  }
  return diff == 0;
}

std::string sha256_hex(const std::string& data) { return ahsha::sha256Hex(data); }

// ================================================================== 密码
std::string hash_password(const std::string& password) {
  std::string salt_hex = random_hex(16);
  std::vector<unsigned char> salt = hex_decode(salt_hex);
  unsigned char digest[32];
  ahsha::pbkdf2HmacSha256(password, std::string(salt.begin(), salt.end()),
                          kPasswordIterations, digest, sizeof(digest));
  return "pbkdf2-sha256$" + std::to_string(kPasswordIterations) + "$" + salt_hex + "$" +
         hex_encode(digest, sizeof(digest));
}

bool verify_password(const std::string& password, const std::string& stored) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    size_t pos = stored.find('$', start);
    if (pos == std::string::npos) {
      parts.push_back(stored.substr(start));
      break;
    }
    parts.push_back(stored.substr(start, pos - start));
    start = pos + 1;
  }
  if (parts.size() != 4 || parts[0] != "pbkdf2-sha256") return false;

  char* end = nullptr;
  unsigned long iterations = std::strtoul(parts[1].c_str(), &end, 10);
  if (end == parts[1].c_str() || *end != '\0' || iterations < 1000 ||
      iterations > 10000000ul) {
    return false;
  }
  std::vector<unsigned char> salt = hex_decode(parts[2]);
  std::vector<unsigned char> expected = hex_decode(parts[3]);
  if (salt.empty() || expected.size() != 32) return false;

  unsigned char digest[32];
  ahsha::pbkdf2HmacSha256(password, std::string(salt.begin(), salt.end()),
                          static_cast<uint32_t>(iterations), digest, sizeof(digest));
  return const_time_eq(hex_encode(digest, sizeof(digest)), parts[3]);
}

// ================================================================== 字符串 / 文件
std::string trim(const std::string& s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && static_cast<unsigned char>(s[b]) <= 0x20) ++b;
  while (e > b && static_cast<unsigned char>(s[e - 1]) <= 0x20) --e;
  return s.substr(b, e - b);
}

std::string to_lower(std::string s) {
  for (auto& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

bool is_valid_utf8(const std::string& s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t extra = 0;
    uint32_t cp = 0;
    if ((c & 0xe0) == 0xc0) {
      extra = 1;
      cp = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
      extra = 2;
      cp = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
      extra = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + extra >= s.size()) return false;
    for (size_t k = 1; k <= extra; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xc0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3f);
    }
    if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) ||
        (extra == 3 && cp < 0x10000)) {
      return false;  // 过长编码
    }
    if (cp >= 0xd800 && cp <= 0xdfff) return false;  // 代理项
    if (cp > 0x10ffff) return false;
    i += extra + 1;
  }
  return true;
}

std::string read_file(const std::string& path, bool& ok) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    ok = false;
    return {};
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  ok = true;
  return ss.str();
}

// ================================================================== JSON
namespace {
const Json& null_json() {
  static const Json value;
  return value;
}
}  // namespace

Json Json::null() { return Json(); }

Json Json::boolean(bool v) {
  Json j;
  j.type = Type::Bool;
  j.bool_value = v;
  return j;
}

Json Json::number(double v) {
  Json j;
  j.type = Type::Number;
  j.number_value = v;
  return j;
}

Json Json::text(const std::string& v) {
  Json j;
  j.type = Type::String;
  j.string_value = v;
  return j;
}

Json Json::make_array() {
  Json j;
  j.type = Type::Array;
  return j;
}

Json Json::make_object() {
  Json j;
  j.type = Type::Object;
  return j;
}

bool Json::has(const std::string& key) const {
  if (type != Type::Object) return false;
  for (const auto& kv : object_value) {
    if (kv.first == key) return true;
  }
  return false;
}

const Json& Json::at(const std::string& key) const {
  if (type == Type::Object) {
    for (const auto& kv : object_value) {
      if (kv.first == key) return kv.second;
    }
  }
  return null_json();
}

Json& Json::operator[](const std::string& key) {
  if (type != Type::Object) {
    type = Type::Object;
    object_value.clear();
  }
  for (auto& kv : object_value) {
    if (kv.first == key) return kv.second;
  }
  object_value.emplace_back(key, Json());
  return object_value.back().second;
}

void Json::set(const std::string& key, const Json& value) { (*this)[key] = value; }

void Json::push(const Json& value) {
  if (type != Type::Array) {
    type = Type::Array;
    array_value.clear();
  }
  array_value.push_back(value);
}

std::string Json::get_string(const std::string& key, const std::string& def) const {
  const Json& v = at(key);
  return v.type == Type::String ? v.string_value : def;
}

double Json::get_number(const std::string& key, double def) const {
  const Json& v = at(key);
  return v.type == Type::Number ? v.number_value : def;
}

bool Json::get_bool(const std::string& key, bool def) const {
  const Json& v = at(key);
  return v.type == Type::Bool ? v.bool_value : def;
}

std::vector<std::string> Json::get_string_array(const std::string& key) const {
  std::vector<std::string> out;
  const Json& v = at(key);
  if (v.type != Type::Array) return out;
  for (const auto& item : v.array_value) {
    if (item.type == Type::String) out.push_back(item.string_value);
  }
  return out;
}

namespace {

void append_utf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7f) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7ff) {
    out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else if (cp <= 0xffff) {
    out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  }
}

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string err;

  explicit Parser(const std::string& text) : s(text) {}

  bool fail(const std::string& msg) {
    if (err.empty()) err = msg + "（偏移 " + std::to_string(i) + "）";
    return false;
  }

  void skip_ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
  }

  bool parse_value(Json& out, int depth) {
    if (depth > 64) return fail("JSON 嵌套过深");
    skip_ws();
    if (i >= s.size()) return fail("JSON 意外结束");
    char c = s[i];
    switch (c) {
      case '{':
        return parse_object(out, depth);
      case '[':
        return parse_array(out, depth);
      case '"': {
        std::string v;
        if (!parse_string(v)) return false;
        out = Json::text(v);
        return true;
      }
      case 't':
        if (s.compare(i, 4, "true") == 0) {
          i += 4;
          out = Json::boolean(true);
          return true;
        }
        return fail("非法字面量（期望 true）");
      case 'f':
        if (s.compare(i, 5, "false") == 0) {
          i += 5;
          out = Json::boolean(false);
          return true;
        }
        return fail("非法字面量（期望 false）");
      case 'n':
        if (s.compare(i, 4, "null") == 0) {
          i += 4;
          out = Json::null();
          return true;
        }
        return fail("非法字面量（期望 null）");
      default:
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out);
        return fail(std::string("非法字符 '") + c + "'");
    }
  }

  bool parse_number(Json& out) {
    size_t start = i;
    if (i < s.size() && s[i] == '-') ++i;
    if (i >= s.size()) return fail("数字不完整");
    if (s[i] == '0') {
      ++i;
    } else if (s[i] >= '1' && s[i] <= '9') {
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    } else {
      return fail("数字格式错误");
    }
    if (i < s.size() && s[i] == '.') {
      ++i;
      if (i >= s.size() || s[i] < '0' || s[i] > '9') return fail("小数位缺失");
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      ++i;
      if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
      if (i >= s.size() || s[i] < '0' || s[i] > '9') return fail("指数位缺失");
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    }
    std::string num = s.substr(start, i - start);
    char* end = nullptr;
    double v = std::strtod(num.c_str(), &end);
    if (end != num.c_str() + num.size()) return fail("数字格式错误");
    out = Json::number(v);
    return true;
  }

  bool parse_string(std::string& out) {
    if (i >= s.size() || s[i] != '"') return fail("期望字符串");
    ++i;
    while (i < s.size()) {
      unsigned char c = static_cast<unsigned char>(s[i++]);
      if (c == '"') return true;
      if (c == '\\') {
        if (i >= s.size()) return fail("字符串转义不完整");
        char e = s[i++];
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
            if (cp >= 0xd800 && cp <= 0xdbff) {
              if (i + 1 >= s.size() || s[i] != '\\' || s[i + 1] != 'u') {
                return fail("代理对不完整");
              }
              i += 2;
              uint32_t lo = 0;
              if (!parse_hex4(lo)) return false;
              if (lo < 0xdc00 || lo > 0xdfff) return fail("代理对非法");
              cp = 0x10000u + ((cp - 0xd800u) << 10) + (lo - 0xdc00u);
            } else if (cp >= 0xdc00 && cp <= 0xdfff) {
              return fail("孤立代理项");
            }
            append_utf8(out, cp);
            break;
          }
          default:
            return fail("非法转义序列");
        }
      } else if (c < 0x20) {
        return fail("字符串含未转义控制字符");
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
    return fail("字符串未闭合");
  }

  bool parse_hex4(uint32_t& value) {
    if (i + 4 > s.size()) return fail("\\u 转义不完整");
    value = 0;
    for (int k = 0; k < 4; ++k) {
      char c = s[i++];
      int v;
      if (c >= '0' && c <= '9') {
        v = c - '0';
      } else if (c >= 'a' && c <= 'f') {
        v = c - 'a' + 10;
      } else if (c >= 'A' && c <= 'F') {
        v = c - 'A' + 10;
      } else {
        return fail("\\u 含非十六进制字符");
      }
      value = (value << 4) | static_cast<uint32_t>(v);
    }
    return true;
  }

  bool parse_object(Json& out, int depth) {
    ++i;  // {
    out = Json::make_object();
    skip_ws();
    if (i < s.size() && s[i] == '}') {
      ++i;
      return true;
    }
    while (true) {
      skip_ws();
      std::string key;
      if (!parse_string(key)) return false;
      skip_ws();
      if (i >= s.size() || s[i] != ':') return fail("对象缺少冒号");
      ++i;
      Json v;
      if (!parse_value(v, depth + 1)) return false;
      out.set(key, v);
      skip_ws();
      if (i >= s.size()) return fail("对象未闭合");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == '}') {
        ++i;
        return true;
      }
      return fail("对象中出现非法分隔符");
    }
  }

  bool parse_array(Json& out, int depth) {
    ++i;  // [
    out = Json::make_array();
    skip_ws();
    if (i < s.size() && s[i] == ']') {
      ++i;
      return true;
    }
    while (true) {
      Json v;
      if (!parse_value(v, depth + 1)) return false;
      out.array_value.push_back(v);
      skip_ws();
      if (i >= s.size()) return fail("数组未闭合");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == ']') {
        ++i;
        return true;
      }
      return fail("数组中出现非法分隔符");
    }
  }
};

void dump_into(const Json& j, std::string& out, int depth) {
  switch (j.type) {
    case Json::Type::Null:
      out += "null";
      break;
    case Json::Type::Bool:
      out += j.bool_value ? "true" : "false";
      break;
    case Json::Type::Number: {
      double v = j.number_value;
      char buf[64];
      if (!std::isfinite(v)) {
        std::snprintf(buf, sizeof(buf), "0");
      } else if (std::floor(v) == v && std::fabs(v) < 9.0e15) {
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
      } else {
        std::snprintf(buf, sizeof(buf), "%.17g", v);
      }
      out += buf;
      break;
    }
    case Json::Type::String: {
      out.push_back('"');
      for (unsigned char c : j.string_value) {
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
              char esc[8];
              std::snprintf(esc, sizeof(esc), "\\u%04x", c);
              out += esc;
            } else {
              out.push_back(static_cast<char>(c));
            }
        }
      }
      out.push_back('"');
      break;
    }
    case Json::Type::Array: {
      out.push_back('[');
      for (size_t k = 0; k < j.array_value.size(); ++k) {
        if (k) out.push_back(',');
        dump_into(j.array_value[k], out, depth + 1);
      }
      out.push_back(']');
      break;
    }
    case Json::Type::Object: {
      out.push_back('{');
      for (size_t k = 0; k < j.object_value.size(); ++k) {
        if (k) out.push_back(',');
        Json key = Json::text(j.object_value[k].first);
        dump_into(key, out, depth + 1);
        out.push_back(':');
        dump_into(j.object_value[k].second, out, depth + 1);
      }
      out.push_back('}');
      break;
    }
  }
}

}  // namespace

std::string Json::dump() const {
  std::string out;
  dump_into(*this, out, 0);
  return out;
}

bool parse_json(const std::string& text, Json& out, std::string& err) {
  Parser p(text);
  if (!p.parse_value(out, 0)) {
    err = p.err.empty() ? "JSON 解析失败" : p.err;
    return false;
  }
  p.skip_ws();
  if (p.i != text.size()) {
    err = "JSON 后存在多余内容（偏移 " + std::to_string(p.i) + "）";
    return false;
  }
  return true;
}

}  // namespace ah
