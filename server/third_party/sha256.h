// sha256.h — 自研 SHA-256 / HMAC-SHA256 / PBKDF2-HMAC-SHA256（header-only）
//
// 目的：单文件、无外部依赖，供鉴权模块做密码派生与令牌哈希。
// 算法：FIPS 180-4（SHA-256）、RFC 2104（HMAC）、RFC 8018（PBKDF2）。
// 说明：本文件只做纯计算，不做任何 I/O 或日志。
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace ahsha {

inline uint32_t rotr32(uint32_t x, int n) {
  return (x >> n) | (x << (32 - n));
}

class Sha256 {
 public:
  Sha256() { reset(); }

  void reset() {
    h_[0] = 0x6a09e667u;
    h_[1] = 0xbb67ae85u;
    h_[2] = 0x3c6ef372u;
    h_[3] = 0xa54ff53au;
    h_[4] = 0x510e527fu;
    h_[5] = 0x9b05688cu;
    h_[6] = 0x1f83d9abu;
    h_[7] = 0x5be0cd19u;
    total_ = 0;
    buflen_ = 0;
  }

  void update(const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    total_ += static_cast<uint64_t>(len);
    while (len > 0) {
      size_t room = 64 - buflen_;
      size_t take = len < room ? len : room;
      std::memcpy(buf_ + buflen_, p, take);
      buflen_ += take;
      p += take;
      len -= take;
      if (buflen_ == 64) {
        transform(buf_);
        buflen_ = 0;
      }
    }
  }

  void finish(uint8_t out[32]) {
    uint64_t bits = total_ * 8ull;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (buflen_ != 56) update(&zero, 1);
    uint8_t len_be[8];
    for (int i = 0; i < 8; ++i) len_be[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
    update(len_be, 8);
    for (int i = 0; i < 8; ++i) {
      out[i * 4 + 0] = static_cast<uint8_t>(h_[i] >> 24);
      out[i * 4 + 1] = static_cast<uint8_t>(h_[i] >> 16);
      out[i * 4 + 2] = static_cast<uint8_t>(h_[i] >> 8);
      out[i * 4 + 3] = static_cast<uint8_t>(h_[i]);
    }
  }

 private:
  void transform(const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
        0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
        0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
        0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
        0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<uint32_t>(block[i * 4 + 0]) << 24) |
             (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
             (static_cast<uint32_t>(block[i * 4 + 3]));
    }
    for (int i = 16; i < 64; ++i) {
      uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
    uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];
    for (int i = 0; i < 64; ++i) {
      uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t temp1 = h + s1 + ch + k[i] + w[i];
      uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t temp2 = s0 + maj;
      h = g; g = f; f = e; e = d + temp1;
      d = c; c = b; b = a; a = temp1 + temp2;
    }
    h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
    h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
  }

  uint32_t h_[8];
  uint64_t total_;
  uint8_t buf_[64];
  size_t buflen_;
};

inline void sha256(const void* data, size_t len, uint8_t out[32]) {
  Sha256 s;
  s.update(data, len);
  s.finish(out);
}

inline void hmacSha256(const void* key, size_t keylen, const void* msg, size_t msglen,
                       uint8_t out[32]) {
  uint8_t k[64];
  std::memset(k, 0, sizeof(k));
  if (keylen > 64) {
    Sha256 s;
    s.update(key, keylen);
    s.finish(k);
  } else if (keylen > 0) {
    std::memcpy(k, key, keylen);
  }
  uint8_t ipad[64], opad[64];
  for (int i = 0; i < 64; ++i) {
    ipad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
    opad[i] = static_cast<uint8_t>(k[i] ^ 0x5c);
  }
  uint8_t inner[32];
  Sha256 si;
  si.update(ipad, sizeof(ipad));
  si.update(msg, msglen);
  si.finish(inner);

  Sha256 so;
  so.update(opad, sizeof(opad));
  so.update(inner, sizeof(inner));
  so.finish(out);
}

// RFC 8018 PBKDF2-HMAC-SHA256。outlen 一般取 32。
inline void pbkdf2HmacSha256(const std::string& password, const std::string& salt,
                             uint32_t iterations, uint8_t* out, size_t outlen) {
  if (iterations == 0) iterations = 1;
  const size_t hlen = 32;
  uint32_t block_index = 1;
  size_t produced = 0;
  uint8_t u[32], t[32];
  while (produced < outlen) {
    std::string msg = salt;
    msg.push_back(static_cast<char>((block_index >> 24) & 0xff));
    msg.push_back(static_cast<char>((block_index >> 16) & 0xff));
    msg.push_back(static_cast<char>((block_index >> 8) & 0xff));
    msg.push_back(static_cast<char>(block_index & 0xff));

    hmacSha256(password.data(), password.size(), msg.data(), msg.size(), u);
    std::memcpy(t, u, hlen);
    for (uint32_t i = 1; i < iterations; ++i) {
      hmacSha256(password.data(), password.size(), u, hlen, u);
      for (size_t j = 0; j < hlen; ++j) t[j] ^= u[j];
    }
    size_t take = outlen - produced < hlen ? outlen - produced : hlen;
    std::memcpy(out + produced, t, take);
    produced += take;
    ++block_index;
  }
}

inline std::string toHex(const uint8_t* data, size_t len) {
  static const char* digits = "0123456789abcdef";
  std::string s;
  s.resize(len * 2);
  for (size_t i = 0; i < len; ++i) {
    s[i * 2] = digits[data[i] >> 4];
    s[i * 2 + 1] = digits[data[i] & 0x0f];
  }
  return s;
}

inline std::string sha256Hex(const std::string& data) {
  uint8_t digest[32];
  sha256(data.data(), data.size(), digest);
  return toHex(digest, sizeof(digest));
}

}  // namespace ahsha
