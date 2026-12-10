// api_profile.cpp — 项目画像（扩展包 / 形态基线 / 能力选择 / 部署登记）
//
// 背景：这四项原先只活在前端内存（web/src/stores/workspace.js），硬刷新即回默认值
// （黑盒/白盒都登记了「配置刷新丢失」）。本文件把它们落到 project_profile 表（db/008）。
//
// 挂载：void mount_profile(httplib::Server&)。路由在 main.cpp 已挂好，本文件不改 main.cpp。
//
// 语义（与 api_projects.cpp 的 D2 安全基线一致）：
//   * deny-by-default：非项目成员一律 404（不返回 403，避免项目探测）。
//     判定 = admin（全项目）| token.project_ids 显式授权 | project_member 有效成员（未软删除）。
//   * 只读角色 client → 403（成员边界先判，非成员仍是 404）。
//   * GET 不存在记录 → 返回默认值（packs=["核心"]，其余空）+ exists=false，不是 404。
//   * PUT 校验失败 → 422，fixes 给出可执行下一步（含允许值）。
//   * 幂等：内容未变 → 200 + changed=false，不写审计（避免刷新/重复保存把审计刷爆）。
//   * 写操作落 audit_event：action=profile.updated，target=project_id，
//     detail 只存 token_id + 各字段长度 + 内容哈希（不存整段 JSON，避免把大配置灌进审计链）。
//   * 错误体统一 {ok:false,error,code,fixes}，成功体 {ok:true,data}。
#include "api_profile.h"
#include "tenant.h"

#include <cstddef>
#include <initializer_list>
#include <regex>
#include <string>
#include <vector>

#include "auth.h"
#include "db.h"
#include "store.h"
#include "util.h"

namespace {

using ahbiz::Error;
using ahbiz::Json;

// 扩展包白名单：与 web/src/stores/rolepacks.js 的 PACKS[].id 一一对应。
// 新增包必须同时改这两处（服务端是唯一裁判，前端只是第一道拦截）。
const std::vector<std::string>& allowed_packs() {
  static const std::vector<std::string> packs = {"核心",     "合规与隐私", "无障碍",
                                                 "平台生态", "独立QA",     "维护迁移"};
  return packs;
}

// 核心包恒开：任何项目都必须包含，PUT 里少了就 422（不允许“取消所有包”）。
constexpr const char* kCorePack = "核心";

// 形态基线条目 id：WIN-B01 / WEB-B02 / API-B100 …（2-6 位大写前缀 + -B + 2-3 位数字）
constexpr const char* kBaselineIdPattern = "^[A-Z]{2,6}-B\\d{2,3}$";

constexpr std::size_t kMaxBaselineIds = 500;    // 单项目基线勾选上限（防脏数据撑爆审计/页面）
constexpr std::size_t kMaxCapabilityKeys = 500; // 同上，能力条目 key
constexpr std::size_t kMaxKeyLength = 128;      // 单个 id/key 的最大长度
constexpr std::size_t kMaxDeployBytes = 4096;   // 部署登记序列化后的上限

// ------------------------------------------------------------------ 通用小工具
bool in_list(const std::vector<std::string>& list, const std::string& value) {
  for (const auto& item : list) {
    if (item == value) return true;
  }
  return false;
}

std::string join_values(const std::vector<std::string>& values, const char* sep) {
  std::string out;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i) out += sep;
    out += values[i];
  }
  return out;
}

std::string quote_list(const std::vector<std::string>& values) {
  std::string out;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i) out += " / ";
    out += "「" + values[i] + "」";
  }
  return out;
}

bool role_in(const AuthContext& ctx, std::initializer_list<const char*> roles) {
  for (const char* r : roles) {
    if (ctx.role == r) return true;
  }
  return false;
}

Error internal_error(const std::exception& e) {
  return ahbiz::make_error(500, "ACC-500-001", std::string("服务内部错误：") + e.what(),
                           {"稍后重试", "查看服务端日志（含 SQL 报错信息）"});
}

// ------------------------------------------------------------------ 鉴权 / 项目边界
bool require_actor(const httplib::Request& req, AuthContext& ctx, Error& error) {
  ctx = auth::authenticate(req);
  if (ctx.ok) return true;
  error = ahbiz::make_error(ahbiz::auth_status(ctx.code),
                            ctx.code.empty() ? "ACC-401-001" : ctx.code,
                            ctx.error.empty() ? "令牌缺失或无效" : ctx.error,
                            {"在 Authorization: Bearer <token> 中携带有效令牌",
                             "确认令牌未撤销、未过期"});
  return false;
}

bool project_exists(const std::string& project_id) {
  if (project_id.empty()) return false;
  ahdb::Stmt st("SELECT 1 FROM project WHERE id = ? LIMIT 1");
  st.bind(1, project_id);
  return st.step();
}

bool is_active_member(const std::string& project_id, const std::string& user_id) {
  ahdb::Stmt st(
      "SELECT 1 FROM project_member "
      "WHERE project_id = ? AND user_id = ? AND deleted_at = '' LIMIT 1");
  st.bind(1, project_id).bind(2, user_id);
  return st.step();
}

// 与 api_projects.cpp 的 can_access_project 完全同语义：
// auth::in_project（admin 全项目 / token 白名单）叠加 project_member，
// 空白名单的普通账号不再被放行（deny-by-default），成员被移除后立即失效。

// 项目是否落在本次请求的租户范围内（与 api_projects.cpp 同语义）
bool project_in_tenant_scope(const AuthContext& ctx, const std::string& project_id) {
  if (ctx.role == "admin") return true;
  const std::vector<std::string> scope =
      ahtenant::effective_tenant_scope(ctx.user_id, ctx.tenant_id, false);
  if (scope.empty()) return false;
  const std::vector<std::string> owner = ahtenant::project_scope(project_id);
  for (const auto& t : owner) {
    for (const auto& sc : scope) {
      if (t == sc) return true;
    }
  }
  return false;
}

bool can_access_project(const AuthContext& ctx, const std::string& project_id) {
  if (project_id.empty()) return false;
  if (!project_exists(project_id)) return false;
  if (ctx.role == "admin") return true;
  // 与 api_projects 保持一致：叠加租户边界（WB2-04 曾漏掉，profile 可跨租户读写）
  if (!project_in_tenant_scope(ctx, project_id)) return false;
  for (const auto& p : ctx.projects) {
    if (p == "*" || p == project_id) return true;
  }
  return is_active_member(project_id, ctx.user_id);
}

Error project_not_found_error(const std::string& project_id) {
  return ahbiz::make_error(404, "ACC-404-001", "项目不存在或无权访问",
                           {"确认项目 ID（如 ENG）",
                            "非成员一律 404：请让 admin/qs 用 "
                            "POST /api/v1/projects/" + project_id + "/members 授权"});
}

// ------------------------------------------------------------------ 画像结构
struct Profile {
  std::vector<std::string> packs;
  std::vector<std::string> baseline;
  std::vector<std::string> capabilities;
  Json deploy = Json::object();
  std::string updated_at;
  std::string updated_by;
  bool exists = false;
};

Profile default_profile() {
  Profile p;
  p.packs.push_back(kCorePack);
  p.deploy = Json::object();
  return p;
}

/** JSON 数组 → string 数组（非字符串元素直接丢弃；解析失败时当作空数组） */
std::vector<std::string> string_array_of(const std::string& text) {
  std::vector<std::string> out;
  if (text.empty()) return out;
  Json parsed;
  std::string err;
  if (!Json::parse(text, parsed, err) || !parsed.is_array()) return out;
  for (const auto& item : parsed.items()) {
    if (item.is_string()) out.push_back(item.as_string());
  }
  return out;
}

Json json_of(const std::vector<std::string>& values) {
  Json arr = Json::array();
  for (const auto& v : values) arr.push_back(Json(v));
  return arr;
}

/** 读 project_profile；无记录返回默认值 + exists=false（GET 不返回 404 的关键） */
Profile load_profile(const std::string& project_id) {
  Profile p = default_profile();
  ahdb::Stmt st(
      "SELECT packs_json, baseline_json, capabilities_json, deploy_json, updated_at, "
      "updated_by FROM project_profile WHERE project_id = ? LIMIT 1");
  st.bind(1, project_id);
  if (!st.step()) return p;
  p.packs = string_array_of(st.text(0));
  // 库里出现空 packs（历史/手工写入）时按「核心恒开」兜底，页面不能显示成「一个包都没有」
  if (p.packs.empty()) p.packs.push_back(kCorePack);
  p.baseline = string_array_of(st.text(1));
  p.capabilities = string_array_of(st.text(2));
  {
    Json parsed;
    std::string err;
    if (Json::parse(st.text(3), parsed, err) && parsed.is_object()) {
      p.deploy = parsed;
    }
  }
  p.updated_at = st.text(4);
  p.updated_by = st.text(5);
  p.exists = true;
  return p;
}

Json profile_json(const std::string& project_id, const Profile& p, bool changed) {
  Json data = Json::object();
  data.set("project", Json(project_id));
  data.set("packs", json_of(p.packs));
  data.set("baseline", json_of(p.baseline));
  data.set("capabilities", json_of(p.capabilities));
  data.set("deploy", p.deploy);
  data.set("updated_at", Json(p.updated_at));
  data.set("updated_by", Json(p.updated_by));
  data.set("exists", Json(p.exists));
  data.set("is_default", Json(!p.exists));  // 页面据此提示「服务端无记录，当前是默认值」
  data.set("changed", Json(changed));       // 幂等：重复 PUT 同一份内容 → false
  return data;
}

/** 去重（保留首次出现顺序）+ 去首尾空白 */
std::vector<std::string> dedupe(const std::vector<std::string>& values) {
  std::vector<std::string> out;
  for (const auto& raw : values) {
    const std::string v = ahbiz::trim_copy(raw);
    if (v.empty()) continue;
    bool seen = false;
    for (const auto& x : out) {
      if (x == v) {
        seen = true;
        break;
      }
    }
    if (!seen) out.push_back(v);
  }
  return out;
}

// ------------------------------------------------------------------ 请求体校验
struct PutInput {
  std::vector<std::string> packs;
  std::vector<std::string> baseline;
  std::vector<std::string> capabilities;
  Json deploy = Json::object();
  std::string deploy_text = "{}";
};

/**
 * 校验 PUT 请求体。失败时把可执行修正建议塞进 fixes（含允许值），全部走 422。
 * 只认 UI 真正会发的四个字段；多余字段忽略（向前兼容）。
 */
bool validate_put_input(const Json& body, PutInput& in, Error& error) {
  std::vector<std::string> fixes;

  const std::vector<std::string>& packs_allowed = allowed_packs();
  const std::string packs_fix = "packs 只能取 " + quote_list(packs_allowed) +
                                " 的子集，且必须包含「核心」";
  std::vector<std::string> packs;
  if (!body.contains("packs") || !body["packs"].is_array()) {
    fixes.push_back("packs 必须是数组：" + packs_fix);
  } else {
    std::vector<std::string> unknown;
    for (const auto& item : body["packs"].items()) {
      if (!item.is_string()) {
        unknown.push_back("<非字符串>");
        continue;
      }
      const std::string v = ahbiz::trim_copy(item.as_string());
      if (v.empty()) continue;
      if (!in_list(packs_allowed, v)) unknown.push_back(v);
      packs.push_back(v);
    }
    if (!unknown.empty()) {
      fixes.push_back("packs 含未知扩展包 " + quote_list(unknown) + "：" + packs_fix);
    }
    packs = dedupe(packs);
    if (!unknown.empty()) {
      // 已经报了未知值，不再重复报「缺核心」，避免 fixes 噪音
    } else if (packs.empty()) {
      fixes.push_back("packs 不能为空：「核心」是恒开包，任何项目都必须包含");
    } else if (!in_list(packs, kCorePack)) {
      fixes.push_back("packs 必须包含「核心」（恒开包，不允许整体关掉）；" + packs_fix);
    }
  }

  std::vector<std::string> baseline;
  if (body.contains("baseline") && !body["baseline"].is_null()) {
    if (!body["baseline"].is_array()) {
      fixes.push_back("baseline 必须是数组（元素形如 WIN-B01 / WEB-B02）");
    } else {
      static const std::regex re(kBaselineIdPattern);
      std::vector<std::string> bad;
      for (const auto& item : body["baseline"].items()) {
        if (!item.is_string()) {
          bad.push_back("<非字符串>");
          continue;
        }
        const std::string v = ahbiz::trim_copy(item.as_string());
        if (v.empty()) continue;
        if (!std::regex_match(v, re)) {
          bad.push_back(v);
          continue;
        }
        baseline.push_back(v);
      }
      baseline = dedupe(baseline);
      if (!bad.empty()) {
        std::string sample;
        for (std::size_t i = 0; i < bad.size() && i < 3; ++i) {
          if (i) sample += "、";
          sample += "「" + bad[i] + "」";
        }
        fixes.push_back("baseline 每项必须匹配 " + std::string(kBaselineIdPattern) +
                        "（2-6 位大写前缀 + -B + 2-3 位数字，如 WIN-B01）；非法值：" +
                        sample);
      }
      if (baseline.size() > kMaxBaselineIds) {
        fixes.push_back("baseline 最多 " + std::to_string(kMaxBaselineIds) +
                        " 项（当前 " + std::to_string(baseline.size()) + " 项）");
      }
    }
  }

  std::vector<std::string> capabilities;
  if (body.contains("capabilities") && !body["capabilities"].is_null()) {
    if (!body["capabilities"].is_array()) {
      fixes.push_back("capabilities 必须是数组（元素是能力条目 key，如 CAP-PERM-01）");
    } else {
      std::vector<std::string> bad;
      for (const auto& item : body["capabilities"].items()) {
        if (!item.is_string()) {
          bad.push_back("<非字符串>");
          continue;
        }
        const std::string v = ahbiz::trim_copy(item.as_string());
        if (v.empty()) continue;
        if (v.size() > kMaxKeyLength) {
          bad.push_back(v.substr(0, 24) + "…");
          continue;
        }
        capabilities.push_back(v);
      }
      capabilities = dedupe(capabilities);
      if (!bad.empty()) {
        fixes.push_back("capabilities 每项必须是非空字符串且不超过 " +
                        std::to_string(kMaxKeyLength) + " 字符；非法值：" + quote_list(bad));
      }
      if (capabilities.size() > kMaxCapabilityKeys) {
        fixes.push_back("capabilities 最多 " + std::to_string(kMaxCapabilityKeys) +
                        " 项（当前 " + std::to_string(capabilities.size()) + " 项）");
      }
    }
  }

  Json deploy = Json::object();
  std::string deploy_text = "{}";
  if (body.contains("deploy") && !body["deploy"].is_null()) {
    if (!body["deploy"].is_object()) {
      fixes.push_back(
          "deploy 必须是 JSON 对象（如 {\"mode\":\"docker-nas\",\"port\":\"8080\"}），"
          "不接受数组或字符串");
    } else {
      deploy = body["deploy"];
      deploy_text = deploy.dump();
      if (deploy_text.size() > kMaxDeployBytes) {
        fixes.push_back("deploy 序列化后最多 " + std::to_string(kMaxDeployBytes) +
                        " 字节（当前 " + std::to_string(deploy_text.size()) + " 字节）");
      }
    }
  }

  if (!fixes.empty()) {
    error = ahbiz::make_error(422, "ACC-422-001", "项目画像参数不合法", fixes);
    return false;
  }

  in.packs = packs;
  in.baseline = baseline;
  in.capabilities = capabilities;
  in.deploy = deploy;
  in.deploy_text = deploy_text;
  return true;
}

// ------------------------------------------------------------------ 审计（append-only）
bool append_profile_audit(const AuthContext& ctx, const std::string& project_id,
                          const PutInput& in, const std::string& content_hash,
                          Error& error) {
  try {
    // detail 只放 token_id + 各字段长度 + 内容哈希：审计链要能追「谁改了、改了几条」，
    // 但不该把整段配置 JSON 存进只增不改的审计表（体积、脱敏、可读性都不合适）。
    Json detail = Json::object();
    detail.set("token_id", Json(ctx.token_id));
    detail.set("packs_len", Json(static_cast<int64_t>(in.packs.size())));
    detail.set("baseline_len", Json(static_cast<int64_t>(in.baseline.size())));
    detail.set("capabilities_len", Json(static_cast<int64_t>(in.capabilities.size())));
    detail.set("deploy_len", Json(static_cast<int64_t>(in.deploy.size())));
    detail.set("content_hash", Json(content_hash));

    std::string audit_error;
    if (!ahdb::append_audit(ctx.user_id, ctx.role, "profile.updated", project_id,
                            detail.dump(), audit_error)) {
      error = ahbiz::make_error(500, "ACC-500-001", "写审计失败：" + audit_error,
                                {"稍后重试", "检查数据库可写、磁盘空间充足"});
      return false;
    }
    return true;
  } catch (const std::exception& e) {
    error = ahbiz::make_error(500, "ACC-500-001",
                              std::string("写审计失败：") + e.what(), {"稍后重试"});
    return false;
  }
}

// ================================================================== GET
void handle_profile_get(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string project_id = req.matches.size() > 1 ? req.matches[1].str() : "";
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, project_not_found_error(project_id));
      return;
    }
    const Profile p = load_profile(project_id);
    ahbiz::respond_ok(res, profile_json(project_id, p, false));
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// ================================================================== PUT
void handle_profile_put(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx;
  Error error;
  if (!require_actor(req, ctx, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  const std::string project_id = req.matches.size() > 1 ? req.matches[1].str() : "";

  // 项目边界先判（非成员 404）→ 再判角色（成员里的 client 403）：
  // 顺序不能反，否则 client 账号可以拿 403/404 的差异探测项目是否存在。
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    if (!can_access_project(ctx, project_id)) {
      ahbiz::respond_error(res, project_not_found_error(project_id));
      return;
    }
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
    return;
  }

  if (role_in(ctx, {"client"})) {
    ahbiz::respond_error(res, ahbiz::make_error(
                                  403, "ACC-403-001",
                                  "client（甲方只读）不能修改项目画像",
                                  {"用 admin/qs 令牌调用 PUT /api/v1/projects/" + project_id +
                                       "/profile",
                                   "甲方只能 GET 查看扩展包 / 基线 / 能力 / 部署登记"}));
    return;
  }

  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }

  PutInput in;
  if (!validate_put_input(body, in, error)) {
    ahbiz::respond_error(res, error);
    return;
  }

  try {
    const std::string now = ah::now_iso8601();
    const std::string packs_text = json_of(in.packs).dump();
    const std::string baseline_text = json_of(in.baseline).dump();
    const std::string capabilities_text = json_of(in.capabilities).dump();
    const std::string content_hash =
        ah::sha256_hex(packs_text + "|" + baseline_text + "|" + capabilities_text + "|" +
                       in.deploy_text);

    std::string updated_at;
    std::string updated_by;
    bool changed = true;
    {
      std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
      const Profile old = load_profile(project_id);
      if (old.exists && old.packs == in.packs && old.baseline == in.baseline &&
          old.capabilities == in.capabilities && old.deploy.dump() == in.deploy_text) {
        // 幂等：同一份内容重复 PUT（页面重复保存 / 网络重试 / 刷新后再保存）
        // 必须 200，且不能再写一条审计，否则审计链会被无意义的重复事件刷爆。
        changed = false;
        updated_at = old.updated_at;
        updated_by = old.updated_by;
      } else {
        exec_or_throw("BEGIN IMMEDIATE");
        bool committed = false;
        try {
          ahdb::Stmt up(
              "INSERT INTO project_profile(project_id, packs_json, baseline_json, "
              "capabilities_json, deploy_json, updated_at, updated_by) VALUES(?,?,?,?,?,?,?) "
              "ON CONFLICT(project_id) DO UPDATE SET packs_json=excluded.packs_json, "
              "baseline_json=excluded.baseline_json, "
              "capabilities_json=excluded.capabilities_json, "
              "deploy_json=excluded.deploy_json, updated_at=excluded.updated_at, "
              "updated_by=excluded.updated_by");
          up.bind(1, project_id).bind(2, packs_text).bind(3, baseline_text);
          up.bind(4, capabilities_text).bind(5, in.deploy_text).bind(6, now);
          up.bind(7, ctx.user_id);
          while (up.step()) {
          }
          exec_or_throw("COMMIT");
          committed = true;
        } catch (...) {
          if (!committed) {
            try {
              exec_or_throw("ROLLBACK");
            } catch (...) {
            }
          }
          throw;
        }
        updated_at = now;
        updated_by = ctx.user_id;
      }
    }

    // 审计只在内容真正变化时写（append-only 表不为重复提交买单）
    if (changed && !append_profile_audit(ctx, project_id, in, content_hash, error)) {
      ahbiz::respond_error(res, error);
      return;
    }

    Profile saved;
    saved.packs = in.packs;
    saved.baseline = in.baseline;
    saved.capabilities = in.capabilities;
    saved.deploy = in.deploy;
    saved.updated_at = updated_at;
    saved.updated_by = updated_by;
    saved.exists = true;
    ahbiz::respond_ok(res, profile_json(project_id, saved, changed));
  } catch (const std::exception& e) {
    ahbiz::respond_error(res, internal_error(e));
  }
}

// CORS 预检：main.cpp 的 post_routing 会把 Allow-Methods 统一写成
// GET, POST, DELETE, OPTIONS（本文件不改 main.cpp），所以跨源直连时浏览器仍可能把 PUT
// 预检拦掉。对策有两条，互不依赖：
//   1) 这里先按画像路径声明一次（同源/反代场景下预检直接通过）；
//   2) 服务端同时挂 POST 同义别名，前端 web/src/api/profile.js 在 PUT 网络失败时自动退回 POST。
void handle_profile_options(const httplib::Request&, httplib::Response& res) {
  res.status = 204;
  res.set_header("Access-Control-Allow-Methods", "GET, PUT, POST, OPTIONS");
  res.set_header("Access-Control-Allow-Headers", "Content-Type, Authorization");
  res.set_header("Access-Control-Max-Age", "600");
}

}  // namespace

void mount_profile(httplib::Server& svr) {
  // GET：不存在时返回默认值（packs=["核心"]）+ exists=false，不是 404
  svr.Get(R"(/api/v1/projects/([A-Za-z0-9._-]+)/profile)", handle_profile_get);
  // PUT 是契约写法；POST 是同义别名（CORS 只放行 GET/POST 的部署环境下可用）
  svr.Put(R"(/api/v1/projects/([A-Za-z0-9._-]+)/profile)", handle_profile_put);
  svr.Post(R"(/api/v1/projects/([A-Za-z0-9._-]+)/profile)", handle_profile_put);
  // 预检：必须在 main.cpp 的 svr.Options(".*") 之前注册（mount_profile 在它前面调用）
  svr.Options(R"(/api/v1/projects/([A-Za-z0-9._-]+)/profile)", handle_profile_options);
}
