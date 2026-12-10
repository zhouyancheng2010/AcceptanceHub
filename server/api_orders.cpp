// api_orders.cpp — 工单 + 交接单 API（D1 契约 §3 / §4）
//
// 挂载：void mount_orders(httplib::Server&)。
// 工单状态机：open→acked→submitted→verified；submitted→rejected→open。
// 所有写操作由 store.cpp 在同一事务内落 order_event + audit_event。
#include "api_orders.h"
#include "api_quota.h"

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
      req, {"project", "project_id", "assignee", "status", "cursor", "limit"});
  ahbiz::Json data;
  if (!ahbiz::Store::get().list_orders(actor, query, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_get(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  ahbiz::Json data;
  if (!ahbiz::Store::get().get_order(actor, id, data, error)) {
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
  {
    std::string quota_err;
    if (!check_quota(actor.tenant_id, "order", 1, quota_err)) {
      ahbiz::Error qerr = ahbiz::make_error(429, "ACC-429-001", quota_err, {});
      ahbiz::respond_error(res, qerr);
      return;
    }
  }
  if (!ahbiz::Store::get().create_order(actor, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_action(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  const std::string action = req.matches.size() > 2 ? req.matches[2].str() : "";
  ahbiz::Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json data;
  if (!ahbiz::Store::get().order_action(actor, id, action, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

// ------------------------------------------------------------------ 交接单
void handle_handovers_list(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json query =
      ahbiz::query_to_json(req, {"project", "project_id", "cursor", "limit"});
  ahbiz::Json data;
  if (!ahbiz::Store::get().list_handovers(actor, query, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_handovers_create(const httplib::Request& req, httplib::Response& res) {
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
  if (!ahbiz::Store::get().create_handover(actor, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_handovers_ack(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  ahbiz::Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json data;
  if (!ahbiz::Store::get().ack_handover(actor, id, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

}  // namespace

void mount_orders(httplib::Server& svr) {
  svr.Get("/api/v1/orders", handle_list);
  svr.Post("/api/v1/orders", handle_create);
  svr.Get(R"(/api/v1/orders/([A-Za-z0-9._-]+))", handle_get);
  svr.Post(R"(/api/v1/orders/([A-Za-z0-9._-]+)/(ack|submit|verify|reopen))",
           handle_action);

  svr.Get("/api/v1/handovers", handle_handovers_list);
  svr.Post("/api/v1/handovers", handle_handovers_create);
  svr.Post(R"(/api/v1/handovers/([A-Za-z0-9._-]+)/ack)", handle_handovers_ack);
}
