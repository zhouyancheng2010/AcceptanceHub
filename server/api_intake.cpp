// api_intake.cpp — 测试资料 API（D1 契约 §5）
//
// 覆盖：cases / cases/import / envs / runs。
// 批量导入上限 1000 条（>1000 → 413，分片/异步留 D2）。
#include "api_intake.h"

#include <string>
#include <vector>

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

void handle_cases_list(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json query = ahbiz::query_to_json(
      req, {"project", "project_id", "target", "cursor", "limit"});
  ahbiz::Json data;
  if (!ahbiz::Store::get().list_cases(actor, query, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_cases_create(const httplib::Request& req, httplib::Response& res) {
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
  if (!ahbiz::Store::get().create_case(actor, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_cases_import(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json body;
  if (!ahbiz::read_json_any(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json items;
  if (body.is_array()) {
    items = body;
  } else if (body["items"].is_array()) {
    items = body["items"];
  } else if (body["cases"].is_array()) {
    items = body["cases"];
  } else {
    error = ahbiz::make_error(422, "ACC-422-001", "cases/import 需要 JSON 数组",
                              {"请求体传 [{...}] 或 {\"items\":[...]}"});
    ahbiz::respond_error(res, error);
    return;
  }
  std::string project = body["project"].string_or(body["project_id"].as_string());
  if (project.empty()) project = ahbiz::query_param(req, "project");
  ahbiz::Json data;
  if (!ahbiz::Store::get().import_cases(actor, project, items, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_envs_list(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json query =
      ahbiz::query_to_json(req, {"project", "project_id", "cursor", "limit"});
  ahbiz::Json data;
  if (!ahbiz::Store::get().list_envs(actor, query, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_envs_create(const httplib::Request& req, httplib::Response& res) {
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
  if (!ahbiz::Store::get().create_env(actor, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_runs_list(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::Json query = ahbiz::query_to_json(
      req, {"project", "project_id", "candidate", "cursor", "limit"});
  ahbiz::Json data;
  if (!ahbiz::Store::get().list_runs(actor, query, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_runs_create(const httplib::Request& req, httplib::Response& res) {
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
  if (!ahbiz::Store::get().create_run(actor, body, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

}  // namespace

void mount_intake(httplib::Server& svr) {
  svr.Get("/api/v1/cases", handle_cases_list);
  svr.Post("/api/v1/cases", handle_cases_create);
  svr.Post("/api/v1/cases/import", handle_cases_import);

  svr.Get("/api/v1/envs", handle_envs_list);
  svr.Post("/api/v1/envs", handle_envs_create);

  svr.Get("/api/v1/runs", handle_runs_list);
  svr.Post("/api/v1/runs", handle_runs_create);
}
