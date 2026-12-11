// api_evidence.cpp — 证据上传/下载/复算 API（D1 契约 §6）
//
// 关键不变量：
//   * SHA256 由服务端复算，客户端声明只做比对；
//   * 内容寻址 data/blobs/<前2位>/<sha256>；
//   * 同候选同 sha 幂等返回已有记录；
//   * 0 字节拒收，>100MB 拒收（413，分片留 D2）。
#include "api_evidence.h"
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

std::string part(const httplib::Request& req, const std::string& name) {
  if (!req.has_file(name)) return "";
  return req.get_file_value(name).content;
}

std::string safe_header_filename(const std::string& name) {
  std::string out;
  for (char c : name) {
    if (c == '"' || c == '\\' || c == '\r' || c == '\n') continue;
    out.push_back(c);
  }
  return out.empty() ? "evidence.bin" : out;
}

void handle_upload(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  if (!req.is_multipart_form_data()) {
    error = ahbiz::make_error(400, "ACC-400-001",
                              "证据上传必须使用 multipart/form-data",
                              {"用 -F project=ENG -F file=@x.png 方式上传"});
    ahbiz::respond_error(res, error);
    return;
  }
  if (!req.has_file("file")) {
    error = ahbiz::make_error(422, "ACC-422-001", "缺少 multipart 字段 file",
                              {"表单字段名必须是 file，例如 -F file=@证据.png"});
    ahbiz::respond_error(res, error);
    return;
  }
  const httplib::MultipartFormData file = req.get_file_value("file");
  if (file.filename.empty()) {
    error = ahbiz::make_error(422, "ACC-422-001", "file 缺少文件名",
                              {"用 -F file=@证据.png 上传真实文件"});
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string project = part(req, "project");
  std::string candidate = part(req, "candidate");
  if (candidate.empty()) candidate = part(req, "candidate_id");
  // BB-03：没有候选版本的证据不成立——追溯链必须锚定到具体版本
  if (candidate.empty()) {
    error = ahbiz::make_error(
        422, "ACC-422-001",
        "缺少 candidate（候选版本）：证据必须锚定到某个候选版本",
        {"先登记候选版本，再用返回的候选 ID 上传证据",
         "若只是临时取证，请先 POST /api/v1/candidates 建立锚点"});
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string target = part(req, "target");
  // BB3-F1：target 必填。否则会入库"无主证据"，提交侧虽会拦，但脏数据与审计已经产生。
  if (target.empty()) {
    error = ahbiz::make_error(422, "ACC-422-001",
                              "缺少 target（证据必须锚定到工单或缺口）",
                              {"target 填工单 ID（如 WO-XXX-0001）或缺口 ID（如 F-0001）",
                               "无主证据不能作为任何结论的凭证"});
    ahbiz::respond_error(res, error);
    return;
  }

  // BB5-F04：target 必须指向已存在的工单或缺口。
  // 之前只校验非空，允许"工单还没创建就先挂单号"（实测可提前 4 秒挂 target 并 200）。
  if (!ahbiz::Store::get().target_exists(target)) {
    error = ahbiz::make_error(422, "ACC-422-005",
                              "target 不存在：" + target,
                              {"先创建工单（POST /api/v1/orders）或缺口（POST /api/v1/findings）",
                               "target 必须是已存在的工单 ID（WO-…）或缺口 ID（F-…）"});
    ahbiz::respond_error(res, error);
    return;
  }
  std::string declared = part(req, "sha256");
  if (declared.empty()) declared = part(req, "declared_sha256");

  ahbiz::Json data;
  {
    std::string quota_err;
    const long long bytes = static_cast<long long>(file.content.size());
    const long long mb = (bytes + 1048575) / 1048576;
    if (!check_quota(actor.tenant_id, "evidence_mb", mb > 0 ? mb : 1, quota_err)) {
      ahbiz::Error qerr = ahbiz::make_error(429, "ACC-429-001", quota_err, {});
      ahbiz::respond_error(res, qerr);
      return;
    }
  }
  if (!ahbiz::Store::get().upload_evidence(actor, project, candidate, target,
                                           file.filename, file.content_type,
                                           file.content, declared, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_meta(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  ahbiz::Json data;
  if (!ahbiz::Store::get().get_evidence(actor, id, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

void handle_content(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  std::string bytes;
  std::string mime;
  std::string filename;
  std::string sha;
  if (!ahbiz::Store::get().evidence_content(actor, id, bytes, mime, filename, sha,
                                            error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  res.status = 200;
  // 一律 attachment：inline 会让 HTML/SVG 证据在浏览器里执行（存储型 XSS）
  res.set_header("Content-Disposition",
                 "attachment; filename=\"" + safe_header_filename(filename) + "\"");
  res.set_header("X-Evidence-Sha256", sha);
  res.set_header("Cache-Control", "private, max-age=0, must-revalidate");
  res.set_content(bytes, "application/octet-stream");
}

void handle_verify(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  ahbiz::Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string id = req.matches.size() > 1 ? req.matches[1].str() : "";
  ahbiz::Json data;
  if (!ahbiz::Store::get().verify_evidence(actor, id, data, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  ahbiz::respond_ok(res, data);
}

}  // namespace

void mount_evidence(httplib::Server& svr) {
  // 100MB 文件 + multipart 边界/字段余量；业务层再精确拒收 >100MB。
  svr.set_payload_max_length(112ULL * 1024 * 1024);
  svr.Post("/api/v1/evidence/upload", handle_upload);
  svr.Get(R"(/api/v1/evidence/([A-Za-z0-9._-]+))", handle_meta);
  svr.Get(R"(/api/v1/evidence/([A-Za-z0-9._-]+)/content)", handle_content);
  svr.Get(R"(/api/v1/evidence/([A-Za-z0-9._-]+)/verify)", handle_verify);
}
