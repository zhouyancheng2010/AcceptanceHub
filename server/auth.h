// auth.h — 鉴权接口（业务 agent 依赖，勿改签名）
#pragma once

#include "httplib.h"

#include <string>
#include <vector>

struct AuthContext {
  bool ok = false;
  std::string user_id;               // app_user.id
  std::string name;
  std::string role;                  // admin|qs|dev|wb|bb|client
  std::vector<std::string> projects; // 允许访问的 project id
  std::string token_id;              // api_token.id
  std::string tenant_id;             // 当前租户（缺省 T-DEFAULT）：最高层边界
  std::string error;                 // 失败原因（中文）
  std::string code;                  // 例如 ACC-401-001
};

namespace auth {

// 从 Authorization: Bearer <token> 解析；失败返回 ok=false，不抛异常。
AuthContext authenticate(const httplib::Request& req);

bool has_role(const AuthContext&, const std::vector<std::string>& roles);

// 项目边界：不在范围内返回 false，调用方应返回 404（不是 403）。
// 语义：admin/qs 全项目；projects 为空表示 D1 尚未开通项目授权（放行）；
//       projects 非空时按白名单精确匹配。
bool in_project(const AuthContext&, const std::string& project_id);

// token 存库用 sha256(token)，不存原文
std::string token_hash(const std::string& token);

}  // namespace auth
