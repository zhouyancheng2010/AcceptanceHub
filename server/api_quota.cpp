// api_quota.cpp — 配额与用量（第三方接入的资源闸门）
//
// 路由：
//   GET  /api/v1/quota                    当前租户 6 个 metric 的 used/limit/remaining/exceeded
//   PUT  /api/v1/quota  {limits:{...}}    仅平台 admin；改限额（-1 = 不限）
//   GET  /api/v1/quota/usage?days=7       近 N 天用量趋势（api.request + 各表增长）
//   POST /api/v1/quota/check {metric,delta}
//        200 {ok:true,...} / 429 {ok:false,error,fixes}
//
// 设计要点：
//   1) 只存限额（010_quota.sql），用量全部实时聚合，不建明细表；
//   2) check_quota() 是给其它模块 create 前调用的唯一判定入口；
//   3) tenant 边界：project 表本身没有 tenant_id（001..009 不能改），改用
//      db/009_tenant.sql 的 tenant_project 映射：
//        - 显式挂到该租户的项目计入该租户；
//        - 未挂载任何租户的项目归 T-DEFAULT（存量兼容，与 ahtenant::project_scope 一致）。
//      未单独配置限额的租户回落到 T-DEFAULT 的 free 档限额。
//   4) “今天/按天”统一按 UTC 自然日，与 audit_event.at / 各表时间列的 Z 时间一致。
//
// 依据：docs/企业级开发标准_V1.0.0.md §2 功能/UI、§5 测试验收；
//       docs/配额接入说明_V0.1.md（接入点与未接入点清单）。
#include "api_quota.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "auth.h"
#include "db.h"
#include "store.h"
#include "util.h"

namespace {

constexpr int64_t kBytesPerMb = 1024 * 1024;
constexpr int64_t kUnlimited = -1;

const char* const kMetricList[] = {"project",        "order",     "evidence_mb",
                                   "run",            "signature", "api_calls_day"};

// 租户项目集合（与 db/009_tenant.sql 的 tenant_project 映射一致）：
//   * 显式挂到该租户的项目；
//   * 未挂载任何租户的项目归 T-DEFAULT（存量兼容，见 009 的迁移注释）。
// 一个项目可挂多个租户（共享项目），此时在每个租户各计一次。
const std::string kTenantProjectsSql =
    "SELECT p.id FROM project p WHERE EXISTS ("
    "SELECT 1 FROM tenant_project tp WHERE tp.project_id = p.id AND tp.tenant_id = ?) "
    "OR (? = 'T-DEFAULT' AND NOT EXISTS ("
    "SELECT 1 FROM tenant_project tp2 WHERE tp2.project_id = p.id))";

// 租户账号集合：显式 tenant_member；T-DEFAULT 额外承接“没有任何租户关系”的存量账号。
// 说明：audit_event 没有 tenant_id 列（001 不能改），这里按 actor 当前成员关系归因；
// 一个账号属于多个租户时，其请求会在每个租户各计一次（见 docs §8 已知限制）。
const std::string kTenantActorsSql =
    "SELECT u.id FROM app_user u WHERE ? = 'T-DEFAULT' AND NOT EXISTS ("
    "SELECT 1 FROM tenant_member tm2 WHERE tm2.user_id = u.id AND tm2.deleted_at = '') "
    "UNION SELECT tm.user_id FROM tenant_member tm "
    "WHERE tm.tenant_id = ? AND tm.deleted_at = ''";

const std::string kApiCallsTodaySql =
    "SELECT COUNT(*) FROM audit_event a WHERE a.action = 'api.request' "
    "AND substr(a.at, 1, 10) = ? AND a.actor IN (" + kTenantActorsSql + ")";

const std::string kApiCallsRangeSql =
    "SELECT substr(a.at, 1, 10) AS d, COUNT(*) FROM audit_event a "
    "WHERE a.action = 'api.request' AND a.at >= ? AND a.actor IN (" +
    kTenantActorsSql + ") GROUP BY d";

bool is_known_metric(const std::string& metric) {
  for (const char* m : kMetricList) {
    if (metric == m) return true;
  }
  return false;
}

std::string metric_label(const std::string& metric) {
  if (metric == "project") return "项目数";
  if (metric == "order") return "工单数";
  if (metric == "evidence_mb") return "证据容量";
  if (metric == "run") return "测试执行数";
  if (metric == "signature") return "签字数";
  if (metric == "api_calls_day") return "每日 API 调用数";
  return metric;
}

std::string metric_unit(const std::string& metric) {
  if (metric == "project") return "个";
  if (metric == "order") return "条";
  if (metric == "evidence_mb") return "MB";
  if (metric == "run") return "次";
  if (metric == "signature") return "次";
  if (metric == "api_calls_day") return "次/日";
  return "";
}

int64_t unit_factor(const std::string& metric) {
  return metric == "evidence_mb" ? kBytesPerMb : 1;
}

double round2(double v) { return std::round(v * 100.0) / 100.0; }

std::string trim_zeros(std::string s) {
  const size_t dot = s.find('.');
  if (dot == std::string::npos) return s;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s.empty() ? "0" : s;
}

// 中文/小数统一保留最多 2 位，避免 ahbiz::Json 的 %.17g 输出 0.10000000000000001。
std::string jnum(double v) {
  if (!std::isfinite(v)) return "0";
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.2f", v);
  return trim_zeros(std::string(buf));
}

std::string jint(int64_t v) { return std::to_string(v); }

std::string jbool(bool v) { return v ? "true" : "false"; }

std::string jstr(const std::string& v) { return ahbiz::Json(v).dump(); }

// ------------------------------------------------------------------ 响应（手工序列化）
void send_json_text(httplib::Response& res, int status, const std::string& body) {
  res.status = status;
  res.set_content(body, "application/json; charset=utf-8");
}

void send_ok_text(httplib::Response& res, const std::string& data_json) {
  send_json_text(res, 200, "{\"ok\":true,\"data\":" + data_json + "}");
}

void send_error_text(httplib::Response& res, int status, const std::string& code,
                     const std::string& error, const std::vector<std::string>& fixes) {
  std::string body = "{\"ok\":false,\"error\":" + jstr(error) + ",\"code\":" + jstr(code) +
                     ",\"fixes\":[";
  for (size_t i = 0; i < fixes.size(); ++i) {
    if (i) body += ",";
    body += jstr(fixes[i]);
  }
  body += "]}";
  send_json_text(res, status, body);
}

int status_for_auth(const std::string& code) {
  if (code.rfind("ACC-5", 0) == 0) return 500;
  if (code == "ACC-403-001") return 403;
  return 401;
}

bool auth_actor(const httplib::Request& req, ahbiz::Actor& actor, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (!ctx.ok) {
    send_error_text(res, status_for_auth(ctx.code),
                    ctx.code.empty() ? "ACC-401-001" : ctx.code,
                    ctx.error.empty() ? "令牌缺失或无效" : ctx.error,
                    {"在 Authorization: Bearer <token> 中携带有效令牌",
                     "确认令牌未撤销、未过期", "重新调用 POST /api/v1/auth/login"});
    return false;
  }
  actor = ahbiz::actor_from(ctx.user_id, ctx.role, ctx.token_id, ctx.projects);
  actor.tenant_id = ctx.tenant_id.empty() ? "T-DEFAULT" : ctx.tenant_id;
  return true;
}

// ------------------------------------------------------------------ SQL 绑定
struct Arg {
  bool is_text = false;
  int64_t number = 0;
  std::string text;
};

Arg text_arg(const std::string& v) {
  Arg a;
  a.is_text = true;
  a.text = v;
  return a;
}

Arg int_arg(int64_t v) {
  Arg a;
  a.number = v;
  return a;
}

void bind_args(ahdb::Stmt& st, const std::vector<Arg>& args) {
  int index = 1;
  for (const auto& a : args) {
    if (a.is_text) {
      st.bind(index++, a.text);
    } else {
      st.bind(index++, a.number);
    }
  }
}

int64_t scalar_int(const std::string& sql, const std::vector<Arg>& args) {
  ahdb::Stmt st(sql);
  bind_args(st, args);
  if (!st.step()) return 0;
  return st.integer(0);
}

std::string today_utc() { return ah::now_iso8601().substr(0, 10); }

// ------------------------------------------------------------------ 用量口径
int64_t used_base(const std::string& tenant_id, const std::string& metric) {
  if (metric == "api_calls_day") {
    return scalar_int(kApiCallsTodaySql,
                      {text_arg(today_utc()), text_arg(tenant_id), text_arg(tenant_id)});
  }
  const std::vector<Arg> scope = {text_arg(tenant_id), text_arg(tenant_id)};
  if (metric == "project") {
    return scalar_int("SELECT COUNT(*) FROM (" + kTenantProjectsSql + ")", scope);
  }
  if (metric == "order") {
    return scalar_int(
        "SELECT COUNT(*) FROM work_order w WHERE w.project_id IN (" + kTenantProjectsSql +
            ")",
        scope);
  }
  if (metric == "evidence_mb") {
    return scalar_int(
        "SELECT COALESCE(SUM(e.bytes), 0) FROM evidence e "
        "WHERE e.origin_project IN (" + kTenantProjectsSql + ")",
        scope);
  }
  if (metric == "run") {
    return scalar_int(
        "SELECT COUNT(*) FROM test_run r WHERE r.project_id IN (" + kTenantProjectsSql +
            ")",
        scope);
  }
  if (metric == "signature") {
    // 001 的旧 signature 表没有 project_id，经 candidate 关联最兼容。
    return scalar_int(
        "SELECT COUNT(*) FROM signature s JOIN candidate c ON c.id = s.candidate_id "
        "WHERE c.project_id IN (" + kTenantProjectsSql + ")",
        scope);
  }
  return 0;
}

struct QuotaLimit {
  int64_t value = kUnlimited;
  std::string updated_at;
  std::string updated_by;
  bool inherited = true;  // true = 未单独配置，沿用 T-DEFAULT
};

QuotaLimit limit_for(const std::string& tenant_id, const std::string& metric) {
  QuotaLimit out;
  auto fetch = [&](const std::string& tenant, QuotaLimit& target) -> bool {
    ahdb::Stmt st(
        "SELECT limit_value, updated_at, updated_by FROM quota "
        "WHERE tenant_id = ? AND metric = ? LIMIT 1");
    st.bind(1, tenant).bind(2, metric);
    if (!st.step()) return false;
    target.value = st.integer(0);
    target.updated_at = st.text(1);
    target.updated_by = st.text(2);
    return true;
  };
  if (fetch(tenant_id, out)) {
    out.inherited = false;
    return out;
  }
  if (tenant_id != "T-DEFAULT" && fetch("T-DEFAULT", out)) {
    out.inherited = true;
    return out;
  }
  out.value = kUnlimited;
  out.inherited = true;
  out.updated_at.clear();
  out.updated_by.clear();
  return out;
}

double display_used(const std::string& metric, int64_t used_base_value) {
  return metric == "evidence_mb"
             ? static_cast<double>(used_base_value) / static_cast<double>(kBytesPerMb)
             : static_cast<double>(used_base_value);
}

struct MetricView {
  std::string metric;
  double used = 0;
  int64_t limit = kUnlimited;
  double remaining = -1;
  bool exceeded = false;
  bool unlimited = false;
  double percent = -1;
  std::string unit;
  std::string source;
  std::string updated_at;
  std::string updated_by;
};

MetricView view_metric(const std::string& tenant_id, const std::string& metric) {
  MetricView view;
  view.metric = metric;
  view.unit = metric_unit(metric);
  const QuotaLimit lim = limit_for(tenant_id, metric);
  const int64_t used = used_base(tenant_id, metric);
  view.limit = lim.value;
  view.unlimited = lim.value < 0;
  view.source = lim.inherited ? "default" : "tenant";
  view.updated_at = lim.updated_at;
  view.updated_by = lim.updated_by;
  view.used = round2(display_used(metric, used));

  // 用基础单位比较，避免 MB 换算的浮点误差。
  const long double used_native = static_cast<long double>(used);
  const long double limit_native =
      view.unlimited ? -1.0L
                     : static_cast<long double>(lim.value) *
                           static_cast<long double>(unit_factor(metric));
  if (view.unlimited) {
    view.remaining = -1;
    view.percent = -1;
    view.exceeded = false;
  } else {
    view.remaining =
        round2(static_cast<double>(limit_native / unit_factor(metric)) - view.used);
    view.exceeded = used_native >= limit_native;
    view.percent = static_cast<double>(used_native) * 100.0 /
                   static_cast<double>(limit_native);
  }
  return view;
}

std::string metric_view_json(const MetricView& view) {
  std::string s = "{\"metric\":" + jstr(view.metric);
  s += ",\"used\":" + jnum(view.used);
  s += ",\"limit\":" + jint(view.limit);
  s += ",\"remaining\":" + (view.unlimited ? jint(-1) : jnum(view.remaining));
  s += ",\"exceeded\":" + jbool(view.exceeded);
  s += ",\"unlimited\":" + jbool(view.unlimited);
  s += ",\"percent\":" + (view.unlimited ? std::string("null") : jnum(view.percent));
  s += ",\"unit\":" + jstr(view.unit);
  s += ",\"source\":" + jstr(view.source);
  s += ",\"updated_at\":" + jstr(view.updated_at);
  s += ",\"updated_by\":" + jstr(view.updated_by);
  s += "}";
  return s;
}

std::string metrics_array_json(const std::string& tenant_id) {
  std::string out = "[";
  bool first = true;
  for (const char* metric : kMetricList) {
    if (!first) out += ",";
    first = false;
    out += metric_view_json(view_metric(tenant_id, metric));
  }
  out += "]";
  return out;
}

// ------------------------------------------------------------------ 判定
struct Verdict {
  bool ok = true;
  bool invalid = false;  // true → 422（metric/delta 非法），否则 429
  std::string error;
  std::vector<std::string> fixes;
  double used = 0;
  int64_t limit = kUnlimited;
  bool unlimited = false;
  double remaining = -1;
  double remaining_after = -1;
  std::string unit;
};

std::vector<std::string> fixes_for(const std::string& metric) {
  if (metric == "project") {
    return {"归档并删除不再使用的项目，释放 project 限额",
            "由平台管理员 PUT /api/v1/quota 提升该租户 project 限额（-1 = 不限）",
            "核对项目归属（project_member 与 tenant_member）是否正确"};
  }
  if (metric == "order") {
    return {"先处理并关闭已完成工单，必要时归档历史工单",
            "由平台管理员 PUT /api/v1/quota 提升 order 限额（-1 = 不限）",
            "把批量导入拆分为多次小批量，避免一次创建大量工单"};
  }
  if (metric == "evidence_mb") {
    return {"删除冗余/重复证据，或压缩后重新上传",
            "清理未被引用的孤儿证据（evidence.orphan = 1）",
            "由平台管理员 PUT /api/v1/quota 提升 evidence_mb 限额（-1 = 不限）"};
  }
  if (metric == "run") {
    return {"合并重复的测试执行记录，不要为同一轮重复建 run",
            "由平台管理员 PUT /api/v1/quota 提升 run 限额（-1 = 不限）"};
  }
  if (metric == "signature") {
    return {"作废重复签字（signature.status = superseded）后再签",
            "由平台管理员 PUT /api/v1/quota 提升 signature 限额（-1 = 不限）"};
  }
  if (metric == "api_calls_day") {
    return {"降低轮询频率，改为事件驱动或增加本地缓存",
            "api_calls_day 按 UTC 自然日统计，次日 00:00Z 自动重置",
            "由平台管理员 PUT /api/v1/quota 提升 api_calls_day 限额（-1 = 不限）"};
  }
  return {};
}

Verdict evaluate(const std::string& tenant_id, const std::string& metric, long long delta) {
  Verdict v;
  v.unit = metric_unit(metric);
  if (!is_known_metric(metric)) {
    v.ok = false;
    v.invalid = true;
    v.error = "未知配额指标：" + metric + "（合法值：project/order/evidence_mb/run/"
              "signature/api_calls_day）";
    v.fixes = {"metric 只能是 project|order|evidence_mb|run|signature|api_calls_day",
               "GET /api/v1/quota 可查看当前租户全部指标"};
    return v;
  }
  if (delta < 0) {
    v.ok = false;
    v.invalid = true;
    v.error = "delta 不能为负（收到 " + std::to_string(delta) + "）";
    v.fixes = {"delta 表示本次写入将增加的用量，必须 >= 0",
               "例如新建 1 条工单传 {\"metric\":\"order\",\"delta\":1}"};
    return v;
  }

  std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
  const QuotaLimit lim = limit_for(tenant_id, metric);
  const int64_t used_native = used_base(tenant_id, metric);
  v.limit = lim.value;
  v.unlimited = lim.value < 0;
  v.used = round2(display_used(metric, used_native));
  if (v.unlimited) {
    v.remaining = -1;
    v.remaining_after = -1;
    return v;
  }

  const long double factor = static_cast<long double>(unit_factor(metric));
  const long double limit_native =
      static_cast<long double>(lim.value) * factor;
  const long double delta_native = static_cast<long double>(delta) * factor;
  const long double after = static_cast<long double>(used_native) + delta_native;
  v.remaining = round2(static_cast<double>(limit_native / factor) - v.used);
  v.remaining_after =
      round2(static_cast<double>((limit_native - after) / factor));

  if (after > limit_native) {
    v.ok = false;
    v.error = "配额超限：" + metric + "（" + metric_label(metric) + "）当前已用 " +
              jnum(v.used) + " / 上限 " + jint(lim.value) + "，本次需要 +" +
              std::to_string(delta) + "，剩余 " +
              jnum(static_cast<double>(std::max<long double>(0.0L, v.remaining))) + "。";
    v.fixes = fixes_for(metric);
    v.fixes.push_back("调用 GET /api/v1/quota 查看该租户全部指标与剩余额度");
  }
  return v;
}

}  // namespace

// ================================================================== 对外判定入口
bool check_quota(const std::string& tenant_id, const std::string& metric,
                 long long delta, std::string& err) {
  try {
    const Verdict v = evaluate(tenant_id, metric, delta);
    if (v.ok) {
      err.clear();
      return true;
    }
    err = v.error;
    if (!v.fixes.empty()) {
      err += "\n修复建议：";
      for (size_t i = 0; i < v.fixes.size(); ++i) {
        err += "\n  " + std::to_string(i + 1) + ". " + v.fixes[i];
      }
    }
    return false;
  } catch (const std::exception& e) {
    err = std::string("配额检查失败（数据库错误）：") + e.what();
    return false;
  }
}

// ================================================================== handlers
namespace {

void handle_get_quota(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  if (!auth_actor(req, actor, res)) return;
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    const std::string data = "{\"tenant_id\":" + jstr(actor.tenant_id) +
                             ",\"as_of\":" + jstr(ah::now_iso8601()) +
                             ",\"metrics\":" + metrics_array_json(actor.tenant_id) + "}";
    send_ok_text(res, data);
  } catch (const std::exception& e) {
    send_error_text(res, 500, "ACC-500-001", std::string("读取配额失败：") + e.what(),
                    {"检查数据库是否可读", "查看服务端日志"});
  }
}

void handle_put_quota(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  if (!auth_actor(req, actor, res)) return;
  if (actor.role != "admin") {
    send_error_text(res, 403, "ACC-403-001", "只有平台管理员（admin）可以修改配额",
                    {"用 admin 账号登录后重试",
                     "普通角色只能 GET /api/v1/quota 查看用量"});
    return;
  }

  ahbiz::Json body;
  ahbiz::Error err;
  if (!ahbiz::read_json_body(req, body, err)) {
    send_error_text(res, err.status, err.code, err.message, err.fixes);
    return;
  }
  const ahbiz::Json* limits = body.find("limits");
  if (!limits || !limits->is_object()) {
    send_error_text(res, 422, "ACC-422-001", "缺少 limits 对象",
                    {"请求体形如 {\"limits\":{\"order\":200}}",
                     "limits 的值必须是整数，-1 表示不限"});
    return;
  }
  if (limits->size() == 0) {
    send_error_text(res, 422, "ACC-422-001", "limits 不能为空",
                    {"至少提交一个指标，例如 {\"limits\":{\"project\":10}}"});
    return;
  }

  std::vector<std::pair<std::string, int64_t>> updates;
  size_t matched = 0;
  for (const char* metric : kMetricList) {
    const ahbiz::Json* value = limits->find(metric);
    if (!value) continue;
    ++matched;
    if (value->type() != ahbiz::Json::Type::Int) {
      send_error_text(res, 422, "ACC-422-001",
                      std::string("limits.") + metric + " 必须是整数",
                      {"限额以整数表示，例如 {\"limits\":{\"" + std::string(metric) +
                          "\":200}}",
                       "-1 表示不限，其余必须 >= 0"});
      return;
    }
    const int64_t v = value->as_int();
    if (v < kUnlimited) {
      send_error_text(res, 422, "ACC-422-001",
                      std::string("limits.") + metric + " 不能为负数（-1 表示不限）",
                      {"负数只允许 -1", "需要不限时提交 -1"});
      return;
    }
    updates.emplace_back(metric, v);
  }
  if (updates.empty()) {
    send_error_text(res, 422, "ACC-422-001", "limits 中没有合法 metric",
                    {"合法 metric：project/order/evidence_mb/run/signature/api_calls_day"});
    return;
  }
  if (matched != limits->size()) {
    send_error_text(res, 422, "ACC-422-001", "limits 含非法 metric",
                    {"合法 metric：project/order/evidence_mb/run/signature/api_calls_day",
                     "未知指标不会被静默忽略，请删除后再提交"});
    return;
  }

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    const std::string now = ah::now_iso8601();
    std::string changed_json = "[";
    bool first_change = true;
    for (const auto& item : updates) {
      const int64_t old_value = limit_for(actor.tenant_id, item.first).value;
      ahdb::Stmt st(
          "INSERT INTO quota(tenant_id, metric, limit_value, updated_at, updated_by) "
          "VALUES(?,?,?,?,?) ON CONFLICT(tenant_id, metric) DO UPDATE SET "
          "limit_value=excluded.limit_value, updated_at=excluded.updated_at, "
          "updated_by=excluded.updated_by");
      st.bind(1, actor.tenant_id)
          .bind(2, item.first)
          .bind(3, item.second)
          .bind(4, now)
          .bind(5, actor.user_id);
      while (st.step()) {
      }
      if (!first_change) changed_json += ",";
      first_change = false;
      changed_json += "{\"metric\":" + jstr(item.first) + ",\"old\":" + jint(old_value) +
                      ",\"new\":" + jint(item.second) + "}";
    }
    changed_json += "]";

    // 业务审计：记录谁在什么时候把哪个指标从多少改到多少（append-only 链）。
    const std::string detail =
        "{\"tenant_id\":" + jstr(actor.tenant_id) + ",\"changed\":" + changed_json +
        ",\"at\":" + jstr(now) + "}";
    std::string audit_err;
    if (!ahdb::append_audit(actor.user_id, actor.role, "quota.updated", actor.tenant_id,
                            detail, audit_err)) {
      send_error_text(res, 500, "ACC-500-001",
                      "配额已保存，但审计事件写入失败：" + audit_err,
                      {"检查 audit_event 表与数据库写权限", "重新提交会覆盖为同一限额"});
      return;
    }

    const std::string data = "{\"tenant_id\":" + jstr(actor.tenant_id) +
                             ",\"changed\":" + changed_json +
                             ",\"metrics\":" + metrics_array_json(actor.tenant_id) + "}";
    send_ok_text(res, data);
  } catch (const std::exception& e) {
    send_error_text(res, 500, "ACC-500-001", std::string("保存配额失败：") + e.what(),
                    {"检查数据库是否可写", "确认 limits 的值在整数范围内"});
  }
}

// ------------------------------------------------------------------ 用量趋势
std::vector<std::string> recent_days(int days) {
  std::vector<std::string> out;
  for (int offset = days - 1; offset >= 0; --offset) {
    ahdb::Stmt st("SELECT date('now', ?)");
    st.bind(1, "-" + std::to_string(offset) + " days");
    std::string day;
    if (st.step()) day = st.text(0);
    if (!day.empty()) out.push_back(day);
  }
  return out;
}

void fill_two_columns(const std::string& sql, const std::vector<Arg>& args,
                      std::map<std::string, int64_t>& first,
                      std::map<std::string, int64_t>* second) {
  ahdb::Stmt st(sql);
  bind_args(st, args);
  while (st.step()) {
    const std::string day = st.text(0);
    first[day] += st.integer(1);
    if (second) (*second)[day] += st.integer(2);
  }
}

int64_t lookup(const std::map<std::string, int64_t>& m, const std::string& day) {
  const auto it = m.find(day);
  return it == m.end() ? 0 : it->second;
}

void handle_usage(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  if (!auth_actor(req, actor, res)) return;

  int days = 7;
  const std::string raw = ahbiz::trim_copy(ahbiz::query_param(req, "days", "7"));
  if (!raw.empty()) {
    int64_t parsed = 0;
    if (!ahbiz::parse_int64(raw, parsed) || parsed < 1 || parsed > 90) {
      send_error_text(res, 422, "ACC-422-001", "days 必须是 1..90 的整数",
                      {"例如 GET /api/v1/quota/usage?days=7"});
      return;
    }
    days = static_cast<int>(parsed);
  }

  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    const std::vector<std::string> days_list = recent_days(days);
    if (days_list.empty()) {
      send_error_text(res, 500, "ACC-500-001", "无法计算日期区间",
                      {"检查数据库 date() 函数是否可用"});
      return;
    }
    const std::string start_day = days_list.front();
    const std::vector<Arg> scope = {text_arg(start_day), text_arg(actor.tenant_id),
                                    text_arg(actor.tenant_id)};

    std::map<std::string, int64_t> api_calls, projects, orders, runs, signatures,
        evidence_count, evidence_bytes, members;
    fill_two_columns(kApiCallsRangeSql, scope, api_calls, nullptr);
    fill_two_columns(
        "SELECT substr(p.created_at, 1, 10) AS d, COUNT(*) FROM project p "
        "WHERE p.created_at >= ? AND p.id IN (" + kTenantProjectsSql + ") GROUP BY d",
        scope, projects, nullptr);
    fill_two_columns(
        "SELECT substr(w.created_at, 1, 10) AS d, COUNT(*) FROM work_order w "
        "WHERE w.created_at >= ? AND w.project_id IN (" + kTenantProjectsSql +
            ") GROUP BY d",
        scope, orders, nullptr);
    fill_two_columns(
        "SELECT substr(r.at, 1, 10) AS d, COUNT(*) FROM test_run r "
        "WHERE r.at >= ? AND r.project_id IN (" + kTenantProjectsSql + ") GROUP BY d",
        scope, runs, nullptr);
    fill_two_columns(
        "SELECT substr(s.signed_at, 1, 10) AS d, COUNT(*) FROM signature s "
        "JOIN candidate c ON c.id = s.candidate_id "
        "WHERE s.signed_at >= ? AND c.project_id IN (" + kTenantProjectsSql +
            ") GROUP BY d",
        scope, signatures, nullptr);
    fill_two_columns(
        "SELECT substr(e.server_at, 1, 10) AS d, COUNT(*), COALESCE(SUM(e.bytes), 0) "
        "FROM evidence e WHERE e.server_at >= ? AND e.origin_project IN (" +
            kTenantProjectsSql + ") GROUP BY d",
        scope, evidence_count, &evidence_bytes);
    fill_two_columns(
        "SELECT substr(pm.created_at, 1, 10) AS d, COUNT(*) FROM project_member pm "
        "WHERE pm.created_at >= ? AND pm.project_id IN (" + kTenantProjectsSql +
            ") GROUP BY d",
        scope, members, nullptr);

    std::string days_json = "[";
    int64_t total_api_calls = 0;
    int64_t total_evidence_bytes = 0;
    for (size_t i = 0; i < days_list.size(); ++i) {
      const std::string& day = days_list[i];
      const int64_t api = lookup(api_calls, day);
      const int64_t ev_bytes = lookup(evidence_bytes, day);
      total_api_calls += api;
      total_evidence_bytes += ev_bytes;
      if (i) days_json += ",";
      days_json += "{\"day\":" + jstr(day);
      days_json += ",\"api_calls\":" + jint(api);
      days_json += ",\"projects_created\":" + jint(lookup(projects, day));
      days_json += ",\"orders_created\":" + jint(lookup(orders, day));
      days_json += ",\"runs_created\":" + jint(lookup(runs, day));
      days_json += ",\"signatures_created\":" + jint(lookup(signatures, day));
      days_json += ",\"evidence_added\":" + jint(lookup(evidence_count, day));
      days_json += ",\"evidence_mb_added\":" +
                   jnum(static_cast<double>(ev_bytes) / static_cast<double>(kBytesPerMb));
      days_json += ",\"members_added\":" + jint(lookup(members, day));
      days_json += "}";
    }
    days_json += "]";

    const std::string data =
        "{\"tenant_id\":" + jstr(actor.tenant_id) + ",\"days\":" + jint(days) +
        ",\"start_day\":" + jstr(start_day) +
        ",\"end_day\":" + jstr(days_list.back()) + ",\"trend\":" + days_json +
        ",\"totals\":{\"api_calls\":" + jint(total_api_calls) +
        ",\"evidence_mb_added\":" +
        jnum(static_cast<double>(total_evidence_bytes) / static_cast<double>(kBytesPerMb)) +
        "}}";
    send_ok_text(res, data);
  } catch (const std::exception& e) {
    send_error_text(res, 500, "ACC-500-001", std::string("读取用量趋势失败：") + e.what(),
                    {"检查数据库是否可读", "确认 signature / test_run 表结构已迁移"});
  }
}

// ------------------------------------------------------------------ 独立判定入口
void handle_check(const httplib::Request& req, httplib::Response& res) {
  ahbiz::Actor actor;
  if (!auth_actor(req, actor, res)) return;

  ahbiz::Json body;
  ahbiz::Error err;
  if (!ahbiz::read_json_body(req, body, err)) {
    send_error_text(res, err.status, err.code, err.message, err.fixes);
    return;
  }
  const ahbiz::Json* metric_json = body.find("metric");
  if (!metric_json || !metric_json->is_string() || metric_json->as_string().empty()) {
    send_error_text(res, 422, "ACC-422-001", "缺少 metric",
                    {"请求体形如 {\"metric\":\"order\",\"delta\":1}",
                     "合法 metric：project/order/evidence_mb/run/signature/api_calls_day"});
    return;
  }
  const std::string metric = metric_json->as_string();
  long long delta = 1;
  const ahbiz::Json* delta_json = body.find("delta");
  if (delta_json) {
    if (delta_json->type() != ahbiz::Json::Type::Int) {
      send_error_text(res, 422, "ACC-422-001", "delta 必须是整数",
                      {"delta 表示本次写入将增加的用量，例如 1",
                       "不传 delta 时默认按 1 判定"});
      return;
    }
    delta = static_cast<long long>(delta_json->as_int());
  }

  try {
    const Verdict v = evaluate(actor.tenant_id, metric, delta);
    if (v.invalid) {
      send_error_text(res, 422, "ACC-422-001", v.error, v.fixes);
      return;
    }
    if (!v.ok) {
      send_error_text(res, 429, "ACC-429-001", v.error, v.fixes);
      return;
    }
    const std::string data =
        "{\"metric\":" + jstr(metric) + ",\"delta\":" + std::to_string(delta) +
        ",\"used\":" + jnum(v.used) + ",\"limit\":" + jint(v.limit) +
        ",\"remaining\":" +
        (v.unlimited ? std::string("-1") : jnum(v.remaining)) +
        ",\"remaining_after\":" +
        (v.unlimited ? std::string("-1") : jnum(v.remaining_after)) +
        ",\"unlimited\":" + jbool(v.unlimited) + ",\"unit\":" + jstr(v.unit) + "}";
    send_ok_text(res, data);
  } catch (const std::exception& e) {
    send_error_text(res, 500, "ACC-500-001", std::string("配额判定失败：") + e.what(),
                    {"检查数据库是否可读", "查看服务端日志"});
  }
}

}  // namespace


// ------------------------------------------------------------------ 账单口径（第三层）
// 按月汇总该租户的用量与限额，供对账/开票参考（不是法律账单）。
void handle_billing(const httplib::Request& req, httplib::Response& res) {
  AuthContext ctx = auth::authenticate(req);
  if (ctx.ok && !auth::has_role(ctx, {"admin", "qs"})) {
    ahbiz::respond_error(res, ahbiz::make_error(403, "ACC-403-001",
                                               "账单口径仅 admin/qs 可读",
                                               {"用管理员或验收方账号查看"}));
    return;
  }
  if (!ctx.ok) {
    ahbiz::respond_error(res, ahbiz::make_error(401, "ACC-401-001", "缺少有效令牌",
                                               {"在 Authorization: Bearer <token> 中携带令牌"}));
    return;
  }
  std::string month = ahbiz::query_param(req, "month", "");
  if (month.empty()) {
    const std::string now = ah::now_iso8601();
    month = now.substr(0, 7);  // YYYY-MM
  }
  const bool month_ok =
      month.size() == 7 && month[4] == '-' &&
      month.substr(0, 4).find_first_not_of("0123456789") == std::string::npos &&
      month.substr(5, 2).find_first_not_of("0123456789") == std::string::npos &&
      std::stoi(month.substr(5, 2)) >= 1 && std::stoi(month.substr(5, 2)) <= 12;
  if (!month_ok) {
    ahbiz::respond_error(res, ahbiz::make_error(422, "ACC-422-001", "month 格式应为 YYYY-MM",
                                               {"示例：?month=2026-12"}));
    return;
  }

  ahbiz::Json metrics = ahbiz::Json::array();
  const char* names[] = {"project", "order", "evidence_mb", "run", "signature", "api_calls_day"};
  for (const char* m : names) {
    const MetricView view = view_metric(ctx.tenant_id, m);
    ahbiz::Json it = ahbiz::Json::object();
    it.set("metric", ahbiz::Json(view.metric));
    it.set("used", ahbiz::Json(view.used));
    it.set("limit", ahbiz::Json(static_cast<double>(view.limit)));
    it.set("unlimited", ahbiz::Json(view.unlimited));
    it.set("over", ahbiz::Json(view.exceeded));
    it.set("unit", ahbiz::Json(view.unit));
    metrics.push_back(it);
  }

  // 当月按天事件（来自 audit_event，仅统计可归因到本租户账号的）
  ahbiz::Json days = ahbiz::Json::array();
  sqlite3* db = db_handle();
  if (db) {
    sqlite3_stmt* st = nullptr;
    const std::string sql =
        "SELECT substr(at,1,10) d, COUNT(*) c FROM audit_event "
        "WHERE action='api.request' AND substr(at,1,7)=? "
        "AND actor IN (SELECT user_id FROM tenant_member WHERE tenant_id=? AND deleted_at='') "
        "GROUP BY d ORDER BY d";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
      sqlite3_bind_text(st, 1, month.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_text(st, 2, ctx.tenant_id.c_str(), -1, SQLITE_TRANSIENT);
      while (sqlite3_step(st) == SQLITE_ROW) {
        ahbiz::Json d = ahbiz::Json::object();
        const unsigned char* p0 = sqlite3_column_text(st, 0);
        d.set("day", ahbiz::Json(p0 ? reinterpret_cast<const char*>(p0) : ""));
        d.set("api_calls", ahbiz::Json(static_cast<double>(sqlite3_column_int64(st, 1))));
        days.push_back(d);
      }
      sqlite3_finalize(st);
    }
  }

  ahbiz::Json data = ahbiz::Json::object();
  data.set("tenant_id", ahbiz::Json(ctx.tenant_id));
  data.set("month", ahbiz::Json(month));
  data.set("generated_at", ahbiz::Json(ah::now_iso8601()));
  data.set("metrics", metrics);
  data.set("daily_api_calls", days);
  data.set("note", ahbiz::Json("用量口径见 docs/配额接入说明_V0.1.md；本接口供对账参考，不是法律账单"));
  ahbiz::respond_ok(res, data);
}

void mount_quota(httplib::Server& svr) {
  svr.Get("/api/v1/quota", handle_get_quota);
  svr.Put("/api/v1/quota", handle_put_quota);
  svr.Get("/api/v1/quota/usage", handle_usage);
  svr.Get("/api/v1/quota/billing", handle_billing);
  svr.Post("/api/v1/quota/check", handle_check);
}
