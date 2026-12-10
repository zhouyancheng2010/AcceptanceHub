// api_review.cpp — 复核 API（D1 契约 §7）
//
// 校验：reviewer != author；evidence 必须含可复算特征（哈希/命令/数字）；
// verdict ∈ {一致, 不一致, 无法判定}。
#include "api_review.h"

#include <string>

#include "auth.h"
#include "store.h"

namespace {

bool auth_actor(const httplib::Request& req, ahbiz::Actor& actor,
                ahbiz::Error& error) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    error = ahbiz::make_error(ahbiz::auth_status(ctx.code),
                              ctx.code.empty() ? "ACC-401-001" : ctx.code,
                              ctx.error.empty() ? "令牌缺失或无效" : ctx.error,
                              {"在 Authorization: Bearer <token> 中携带有效令牌"});
    return false;
  }
  actor = ahbiz::actor_from(ctx.user_id, ctx.role, ctx.token_id, ctx.projects);
  return true;
}

void handle_list(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json query = ahbiz::query_to_json(
      req, {"project", "project_id", "subject", "cursor", "limit"});
  ahbiz::Json data;
  if (!ahbiz::Store::get().list_reviews(actor, query, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_create(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json data;
  if (!ahbiz::Store::get().create_review(actor, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

}  // namespace

void mount_review(httplib::Server& svr) {
  svr.Get("/api/v1/reviews", handle_list);
  svr.Post("/api/v1/reviews", handle_create);
}
