// api_signature.cpp — 签字与放行结论（白盒 WB-05）
//
// 问题：签字页的「可放行」结论原先只由前端 localStorage（prefs.evidenceRate）与
//       mock kpi 决定，doSign() 只写本地 logAudit，服务端零记录。
// 做法：签字结论一律由服务端重算五条准入条件，POST 不信任前端传的结论；
//       通过后写入 signature（含 basis_json 快照）并追写审计链。
//
// 准入五条（与 db/007_signature.sql 文件头、GET /signatures/precheck 一一对应）：
//   1. 候选存在、属于该项目，且 status='frozen'
//   2. 项目未闭环 P0 工单数 = 0（severity='P0' 且 status 不在 verified/closed）
//   3. 项目已 submit 但未 verified 的工单数 = 0（status='submitted'）
//   4. 候选证据数 > 0，且每条 submit 引用的 evidence_sha 都能在同一候选的 evidence 里查到
//   5. 签字人 ≠ 复核人（同候选 review_record.author 不能是当前签字人）
//
// 状态码：
//   200 列表 / precheck / 签字成功
//   401 令牌缺失或无效        403 甲方（client）只读        404 越权项目
//   409 同一候选重复签字      422 准入不通过（ACC-422-009，fixes 逐条给实际值）
//   500 内部错误
#include "api_signature.h"
#include "api_quota.h"

#include <cstdio>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "auth.h"
#include "db.h"
#include "store.h"
#include "util.h"

namespace {

using ahbiz::Actor;
using ahbiz::Error;
using ahbiz::Json;

// ================================================================== 小工具
std::string now_iso() { return ah::now_iso8601(); }

void exec_sql(const std::string& sql) {
  sqlite3* db = db_handle();
  if (!db) throw std::runtime_error("数据库未初始化");
  char* msg = nullptr;
  if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &msg) != SQLITE_OK) {
    const std::string text = msg ? std::string(msg) : std::string(sqlite3_errmsg(db));
    if (msg) sqlite3_free(msg);
    throw std::runtime_error(text + "；SQL=" + sql);
  }
  if (msg) sqlite3_free(msg);
}

int64_t scalar_int(const std::string& sql) {
  ahdb::Stmt st(sql);
  return st.step() ? st.integer(0) : 0;
}

// COUNT(*) 带一个 TEXT 参数（项目 / 候选）；漏 bind 会让 ? 为 NULL、计数恒为 0
int64_t count_text(const std::string& sql, const std::string& value) {
  ahdb::Stmt st(sql);
  st.bind(1, value);
  return st.step() ? st.integer(0) : 0;
}

int64_t count_text2(const std::string& sql, const std::string& a, const std::string& b) {
  ahdb::Stmt st(sql);
  st.bind(1, a);
  st.bind(2, b);
  return st.step() ? st.integer(0) : 0;
}

std::set<std::string> table_columns(const std::string& table) {
  std::set<std::string> cols;
  sqlite3* db = db_handle();
  if (!db) return cols;
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db, ("PRAGMA table_info(" + table + ")").c_str(), -1, &st,
                         nullptr) != SQLITE_OK) {
    return cols;
  }
  while (sqlite3_step(st) == SQLITE_ROW) {
    const unsigned char* p = sqlite3_column_text(st, 1);
    if (p) cols.insert(reinterpret_cast<const char*>(p));
  }
  sqlite3_finalize(st);
  return cols;
}

bool table_exists(const std::string& table) {
  ahdb::Stmt st("SELECT 1 FROM sqlite_master WHERE type='table' AND name=? LIMIT 1");
  st.bind(1, table);
  return st.step();
}

// 007_signature.sql 的目标结构（与文件中的 DDL 保持一致）
const char* kCreateSignature =
    "CREATE TABLE IF NOT EXISTS signature ("
    "  id TEXT PRIMARY KEY,"
    "  project_id TEXT NOT NULL REFERENCES project(id),"
    "  candidate_id TEXT NOT NULL REFERENCES candidate(id),"
    "  kind TEXT NOT NULL DEFAULT 'accept',"
    "  verdict TEXT NOT NULL DEFAULT 'pass',"
    "  basis_json TEXT NOT NULL DEFAULT '{}',"
    "  signer_user_id TEXT NOT NULL,"
    "  signer_role TEXT NOT NULL,"
    "  note TEXT NOT NULL DEFAULT '',"
    "  signed_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
    ")";

// 已有库对齐：001_core.sql 已建过一张列集合不同的旧 signature 表。
// SQLite 没有条件 DDL，所以放在服务端启动（mount_signature）时做一次幂等对齐。
// 详见 db/007_signature.sql 文件头「与 001_core.sql 的关系」。
void ensure_schema() {
  if (!db_handle()) return;
  std::set<std::string> cols = table_columns("signature");
  if (cols.empty()) {
    exec_sql(kCreateSignature);
    cols = table_columns("signature");
  }

  if (cols.count("basis_json") == 0) {
    const int64_t rows = scalar_int("SELECT COUNT(*) FROM signature");
    if (rows == 0 && !table_exists("signature_legacy_001")) {
      // 旧表没有任何写入方（001 的签名表未被业务代码使用），重命名留痕后按新结构重建。
      exec_sql("ALTER TABLE signature RENAME TO signature_legacy_001");
      exec_sql(kCreateSignature);
    } else {
      // 旧表有数据：逐列补齐新列，绝不丢旧行。
      struct Col {
        const char* name;
        const char* ddl;
      };
      static const Col kCols[] = {
          {"project_id", "ALTER TABLE signature ADD COLUMN project_id TEXT NOT NULL DEFAULT ''"},
          {"kind", "ALTER TABLE signature ADD COLUMN kind TEXT NOT NULL DEFAULT 'accept'"},
          {"verdict", "ALTER TABLE signature ADD COLUMN verdict TEXT NOT NULL DEFAULT 'pass'"},
          {"basis_json", "ALTER TABLE signature ADD COLUMN basis_json TEXT NOT NULL DEFAULT '{}'"},
          {"signer_user_id", "ALTER TABLE signature ADD COLUMN signer_user_id TEXT NOT NULL DEFAULT ''"},
          {"signer_role", "ALTER TABLE signature ADD COLUMN signer_role TEXT NOT NULL DEFAULT ''"},
          {"note", "ALTER TABLE signature ADD COLUMN note TEXT NOT NULL DEFAULT ''"},
          {"signed_at", "ALTER TABLE signature ADD COLUMN signed_at TEXT NOT NULL DEFAULT ''"},
      };
      for (const auto& col : kCols) {
        if (cols.find(col.name) == cols.end()) exec_sql(col.ddl);
      }
      cols = table_columns("signature");
      if (cols.count("at")) {
        exec_sql("UPDATE signature SET signed_at = at "
                 "WHERE (signed_at IS NULL OR signed_at = '') AND at IS NOT NULL");
      }
      if (cols.count("project_id")) {
        exec_sql("UPDATE signature SET project_id = "
                 "(SELECT project_id FROM candidate c WHERE c.id = signature.candidate_id) "
                 "WHERE (project_id IS NULL OR project_id = '')");
      }
      if (cols.count("signer_user_id")) {
        exec_sql("UPDATE signature SET signer_user_id = 'legacy' "
                 "WHERE signer_user_id IS NULL OR signer_user_id = ''");
      }
    }
    cols = table_columns("signature");
  }

  // 索引：必须在 project_id / signed_at 补齐之后建（否则旧库上会 no such column）
  exec_sql("CREATE INDEX IF NOT EXISTS idx_sig_project ON signature(project_id, signed_at)");
  exec_sql("CREATE INDEX IF NOT EXISTS idx_sig_candidate ON signature(candidate_id)");
  try {
    // 数据层兜住「同一候选重复签字」；旧库若已有重复行则跳过（应用层仍会 409）。
    exec_sql("CREATE UNIQUE INDEX IF NOT EXISTS uq_sig_candidate ON signature(candidate_id)");
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[signature] 唯一索引未建立（可能是旧数据重复）：%s\n", e.what());
  }
}

// ================================================================== 鉴权
bool auth_actor(const httplib::Request& req, Actor& actor, Error& error) {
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

// ================================================================== 准入计算
struct CandidateRow {
  bool found = false;
  std::string id;
  std::string project;
  std::string version;
  std::string sha256;
  std::string status;
};

struct CheckItem {
  std::string key;
  std::string title;
  std::string desc;
  bool ok = false;
  std::string value;      // 当前实际值（人话）
  std::string threshold;  // 门槛
  std::string fix;        // 不通过时的可执行修正
  std::string current;    // 当前原始值（给机器看）
};

struct Admission {
  bool ok = false;
  CandidateRow candidate;
  std::vector<CheckItem> items;
  std::vector<std::string> fixes;
  Json basis = Json::object();
};

std::string join_int(int64_t n) { return std::to_string(static_cast<long long>(n)); }

bool load_candidate(const std::string& project, const std::string& candidate,
                    CandidateRow& row) {
  ahdb::Stmt st(
      "SELECT id,project_id,version,sha256,status FROM candidate "
      "WHERE id=? AND project_id=? LIMIT 1");
  st.bind(1, candidate);
  st.bind(2, project);
  if (!st.step()) return false;
  row.found = true;
  row.id = st.text(0);
  row.project = st.text(1);
  row.version = st.text(2);
  row.sha256 = st.text(3);
  row.status = st.text(4);
  return true;
}

Admission compute_admission(const std::string& project, const std::string& candidate,
                            const std::string& signer_user_id,
                            const std::string& signer_role) {
  Admission adm;
  load_candidate(project, candidate, adm.candidate);

  // ---------------- 1. 候选已冻结
  {
    CheckItem c;
    c.key = "candidate_frozen";
    c.title = "候选版本已冻结";
    c.desc = "冻结后才允许取证与签字；冻结后任何改动都必须换新版本号";
    c.threshold = "candidate.status = frozen";
    c.ok = adm.candidate.found && adm.candidate.status == "frozen";
    if (!adm.candidate.found) {
      c.value = "候选不存在或不属于该项目（candidate=" + candidate + "）";
      c.current = "missing";
      c.fix = "确认 candidate ID 与 project 归属；先 POST /api/v1/candidates 登记候选版本";
    } else {
      c.value = adm.candidate.id + " / " + adm.candidate.version + " · 状态=" +
                adm.candidate.status;
      c.current = adm.candidate.status;
      c.fix = "先冻结候选（POST /api/v1/candidates/" + adm.candidate.id + "/freeze）";
    }
    adm.items.push_back(c);
  }

  // ---------------- 2. 未闭环 P0 = 0
  const int64_t open_p0 = count_text(
      "SELECT COUNT(*) FROM work_order WHERE project_id=? AND severity='P0' "
      "AND status NOT IN ('verified','closed')", project);
  {
    CheckItem c;
    c.key = "open_p0";
    c.title = "P0 工单清零";
    c.desc = "severity=P0 且 status 不在 verified/closed 的工单数必须为 0";
    c.threshold = "= 0 条";
    c.ok = open_p0 == 0;
    c.value = join_int(open_p0) + " 条未闭环 P0";
    c.current = join_int(open_p0);
    c.fix = "把 P0 工单推进到 verified/closed 后再签字（当前 " + join_int(open_p0) + " 条）";
    adm.items.push_back(c);
  }

  // ---------------- 3. 已 submit 未 verified = 0
  const int64_t submitted = count_text(
      "SELECT COUNT(*) FROM work_order WHERE project_id=? AND status='submitted'", project);
  {
    CheckItem c;
    c.key = "submitted_unverified";
    c.title = "无待复核提交";
    c.desc = "已 submit 但未 verified 的工单必须先复核完（submitted → verified/rejected）";
    c.threshold = "= 0 条";
    c.ok = submitted == 0;
    c.value = join_int(submitted) + " 条已 submit 未 verified";
    c.current = join_int(submitted);
    c.fix = "先复核这些工单（POST /api/v1/orders/{id}/verify），当前 " +
            join_int(submitted) + " 条";
    adm.items.push_back(c);
  }

  // ---------------- 4. 证据齐套（候选证据 > 0 且 submit 引用可查）
  const int64_t evidence_project =
      count_text("SELECT COUNT(*) FROM evidence WHERE origin_project=?", project);
  const int64_t evidence_candidate =
      count_text("SELECT COUNT(*) FROM evidence WHERE candidate_id=?", candidate);
  std::vector<std::string> submit_shas;
  std::vector<std::string> missing_shas;
  {
    ahdb::Stmt st(
        "SELECT e.payload_json FROM order_event e "
        "JOIN work_order w ON w.id = e.order_id "
        "WHERE w.project_id=? AND e.action='submit' ORDER BY e.at, e.id");
    st.bind(1, project);
    std::vector<std::string> shas;
    while (st.step()) {
      const std::string payload_text = st.text(0);
      Json payload;
      std::string parse_error;
      if (!Json::parse(payload_text, payload, parse_error)) continue;
      const std::string sha =
          ahbiz::to_lower_ascii(ahbiz::trim_copy(payload["evidence_sha"].as_string()));
      if (!sha.empty()) shas.push_back(sha);
    }
    std::set<std::string> seen;
    for (const auto& sha : shas) {
      if (!seen.insert(sha).second) continue;
      submit_shas.push_back(sha);
      ahdb::Stmt ex("SELECT 1 FROM evidence WHERE sha256=? AND candidate_id=? LIMIT 1");
      ex.bind(1, sha);
      ex.bind(2, candidate);
      if (!ex.step()) missing_shas.push_back(sha);
    }
  }
  {
    CheckItem c;
    c.key = "evidence";
    c.title = "证据齐套且可查";
    c.desc = "该候选证据数 > 0，且每条工单 submit 引用的 evidence_sha 都能在证据库中查到"
             "（同一候选）";
    c.threshold = "≥ 1 条；submit 引用缺失 = 0 条";
    c.ok = evidence_candidate > 0 && missing_shas.empty();
    c.value = "候选证据 " + join_int(evidence_candidate) + " 条（项目共 " +
              join_int(evidence_project) + " 条）；submit 引用 " +
              join_int(static_cast<int64_t>(submit_shas.size())) + " 条，缺失 " +
              join_int(static_cast<int64_t>(missing_shas.size())) + " 条";
    c.current = join_int(evidence_candidate);
    if (evidence_candidate == 0) {
      c.fix = "先给该候选上传证据（POST /api/v1/evidence/upload，candidate=" +
              candidate + "）";
    } else if (!missing_shas.empty()) {
      c.fix = "补齐 submit 引用的证据（当前查不到：" + missing_shas[0] + "）";
    }
    adm.items.push_back(c);
  }

  // ---------------- 5. 签字人 ≠ 复核人（比对 review_record.reviewer，而不是 author）
  const int64_t review_total = count_text2(
      "SELECT COUNT(*) FROM review_record WHERE project_id=? AND subject=?", project,
      candidate);
  int64_t review_author_is_signer = 0;
  if (!signer_user_id.empty()) {
    ahdb::Stmt st(
        "SELECT COUNT(*) FROM review_record WHERE project_id=? AND subject=? AND reviewer=?");
    st.bind(1, project);
    st.bind(2, candidate);
    st.bind(3, signer_user_id);
    if (st.step()) review_author_is_signer = st.integer(0);
  }
  {
    CheckItem c;
    c.key = "signer_not_reviewer";
    c.title = "签字人 ≠ 复核人";
    c.desc = "同一 subject（候选）的复核记录 author 不能是当前签字人：否则等于自己复核自己";
    c.threshold = "= 0 条签字人本人的复核记录";
    c.ok = review_author_is_signer == 0;
    c.value = review_total == 0
                  ? "0 条同候选复核记录（无签字人自审）"
                  : join_int(review_total) + " 条同候选复核记录，其中签字人本人 " +
                        join_int(review_author_is_signer) + " 条";
    c.current = join_int(review_author_is_signer);
    c.fix = "换一名没有参与该候选复核的人签字（签字人≠复核人）";
    adm.items.push_back(c);
  }

  // ---------------- 汇总
  adm.ok = true;
  for (size_t i = 0; i < adm.items.size(); ++i) {
    if (adm.items[i].ok) continue;
    adm.ok = false;
    adm.fixes.push_back("第 " + std::to_string(i + 1) + " 项「" + adm.items[i].title +
                        "」不通过：当前 " + adm.items[i].value + "（门槛 " +
                        adm.items[i].threshold + "）→ " + adm.items[i].fix);
  }

  // 快照：只存"算的时候"的事实，事后不再重算（数据会变）
  const std::string computed_at = now_iso();
  Json thresholds = Json::object();
  thresholds.set("open_p0", Json("=0"));
  thresholds.set("submitted_unverified", Json("=0"));
  thresholds.set("evidence_candidate_min", Json(">=1"));
  thresholds.set("submit_evidence_missing", Json("=0"));
  thresholds.set("review_author_is_signer", Json("=0"));

  Json checks = Json::array();
  for (const auto& item : adm.items) {
    Json c = Json::object();
    c.set("key", Json(item.key));
    c.set("ok", Json(item.ok));
    c.set("value", Json(item.value));
    c.set("current", Json(item.current));
    c.set("threshold", Json(item.threshold));
    checks.push_back(c);
  }

  Json basis = Json::object();
  basis.set("schema", Json("wb05.admission.v1"));
  basis.set("computed_at", Json(computed_at));
  basis.set("project", Json(project));
  basis.set("candidate", Json(candidate));
  basis.set("candidate_found", Json(adm.candidate.found));
  basis.set("candidate_version", Json(adm.candidate.version));
  basis.set("candidate_sha256", Json(adm.candidate.sha256));
  basis.set("candidate_status", Json(adm.candidate.status));
  basis.set("open_p0", Json(open_p0));
  basis.set("submitted_unverified", Json(submitted));
  basis.set("evidence_total_project", Json(evidence_project));
  basis.set("evidence_total_candidate", Json(evidence_candidate));
  basis.set("submit_total", Json(static_cast<int64_t>(submit_shas.size())));
  basis.set("submit_evidence_missing",
            Json(static_cast<int64_t>(missing_shas.size())));
  {
    Json arr = Json::array();
    for (const auto& sha : missing_shas) arr.push_back(Json(sha));
    basis.set("submit_evidence_missing_sha", arr);
  }
  basis.set("review_total", Json(review_total));
  basis.set("review_author_is_signer", Json(review_author_is_signer));
  basis.set("signer_user_id", Json(signer_user_id));
  basis.set("signer_role", Json(signer_role));
  basis.set("thresholds", thresholds);
  basis.set("checks", checks);
  adm.basis = basis;
  return adm;
}

Json item_to_json(const CheckItem& item, size_t index) {
  Json j = Json::object();
  j.set("no", Json(static_cast<int64_t>(index + 1)));
  j.set("key", Json(item.key));
  j.set("title", Json(item.title));
  j.set("desc", Json(item.desc));
  j.set("ok", Json(item.ok));
  j.set("value", Json(item.value));
  j.set("current", Json(item.current));
  j.set("threshold", Json(item.threshold));
  j.set("fix", Json(item.fix));
  return j;
}

// ================================================================== 行序列化
std::string signature_columns_sql() {
  return "id,project_id,candidate_id,kind,verdict,basis_json,signer_user_id,"
         "signer_role,note,signed_at";
}

Json signature_from_stmt(const ahdb::Stmt& st) {
  Json o = Json::object();
  o.set("id", Json(st.text(0)));
  o.set("project", Json(st.text(1)));
  o.set("project_id", Json(st.text(1)));
  o.set("candidate", Json(st.text(2)));
  o.set("candidate_id", Json(st.text(2)));
  o.set("kind", Json(st.text(3)));
  o.set("verdict", Json(st.text(4)));
  const std::string basis_text = st.text(5);
  Json basis;
  std::string parse_error;
  if (!basis_text.empty() && Json::parse(basis_text, basis, parse_error)) {
    o.set("basis", basis);
  } else {
    o.set("basis", Json::object());
  }
  o.set("signer_user_id", Json(st.text(6)));
  o.set("signer_role", Json(st.text(7)));
  o.set("note", Json(st.text(8)));
  o.set("signed_at", Json(st.text(9)));
  return o;
}

// ================================================================== handlers
void handle_list(const httplib::Request& req, httplib::Response& res) {
  Actor actor;
  Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    const Json query = ahbiz::query_to_json(req, {"project", "project_id", "candidate",
                                                  "cursor", "limit"});
    std::string project = query["project"].as_string();
    if (project.empty()) project = query["project_id"].as_string();
    const std::string candidate = query["candidate"].as_string();

    std::vector<std::string> projects;
    if (!project.empty()) {
      if (!ahbiz::in_project(actor, project)) {
        error = ahbiz::make_error(404, "ACC-404-001", "项目不存在或无权访问",
                                  {"确认 token 的 projects 是否包含该 project"});
        ahbiz::respond_error(res, error);
        return;
      }
      projects.push_back(project);
    } else if (actor.projects.empty()) {
      error = ahbiz::make_error(403, "ACC-403-001", "当前令牌未绑定任何项目",
                                {"用 qs/admin 重新签发带 project_ids 的 token"});
      ahbiz::respond_error(res, error);
      return;
    } else {
      projects = actor.projects;
    }

    std::string cursor_at;
    std::string cursor_id;
    const std::string cursor = query["cursor"].as_string();
    if (!cursor.empty()) {
      std::string raw;
      if (!ahbiz::base64_decode(cursor, raw)) {
        error = ahbiz::make_error(400, "ACC-400-001", "cursor 不是合法 base64",
                                  {"省略 cursor 从第一页开始"});
        ahbiz::respond_error(res, error);
        return;
      }
      const size_t pos = raw.rfind('|');
      if (pos == std::string::npos || pos == 0 || pos + 1 >= raw.size()) {
        error = ahbiz::make_error(400, "ACC-400-001", "cursor 内容非法",
                                  {"cursor 应为 base64(signed_at + '|' + id)"});
        ahbiz::respond_error(res, error);
        return;
      }
      cursor_at = raw.substr(0, pos);
      cursor_id = raw.substr(pos + 1);
    }

    int64_t limit = query["limit"].as_int(50);
    if (limit <= 0) limit = 50;
    if (limit > 200) limit = 200;

    std::string sql = "SELECT " + signature_columns_sql() +
                      " FROM signature WHERE project_id IN (";
    for (size_t i = 0; i < projects.size(); ++i) {
      if (i) sql += ",";
      sql += "?";
    }
    sql += ")";
    std::vector<std::string> params = projects;
    if (!candidate.empty()) {
      sql += " AND candidate_id = ?";
      params.push_back(candidate);
    }
    if (!cursor_at.empty()) {
      sql += " AND (signed_at < ? OR (signed_at = ? AND id < ?))";
      params.push_back(cursor_at);
      params.push_back(cursor_at);
      params.push_back(cursor_id);
    }
    sql += " ORDER BY signed_at DESC, id DESC LIMIT ?";

    ahdb::Stmt st(sql);
    int idx = 1;
    for (const auto& p : params) st.bind(idx++, p);
    st.bind(idx++, limit + 1);

    Json items = Json::array();
    while (st.step()) items.push_back(signature_from_stmt(st));
    bool has_more = static_cast<int64_t>(items.size()) > limit;
    std::string next_cursor;
    if (has_more) {
      Json trimmed = Json::array();
      for (int64_t i = 0; i < limit && i < static_cast<int64_t>(items.size()); ++i) {
        trimmed.push_back(items.at(static_cast<size_t>(i)));
      }
      const Json& last = trimmed.at(trimmed.size() - 1);
      next_cursor = ahbiz::base64_encode(last["signed_at"].as_string() + "|" +
                                         last["id"].as_string());
      items = trimmed;
    }

    Json data = Json::object();
    data.set("items", items);
    data.set("next_cursor", Json(next_cursor));
    data.set("project", Json(project));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    error = ahbiz::make_error(500, "ACC-500-001", std::string("读取签字失败：") + e.what(),
                              {"查看服务端日志", "确认数据库可读"});
    ahbiz::respond_error(res, error);
  }
}

void handle_precheck(const httplib::Request& req, httplib::Response& res) {
  // BB3-E3：候选不存在要 404，而不是 200 + 空字段（避免把「不存在」当成「未就绪」）
  {
    const std::string cand0 = ahbiz::query_param(req, "candidate", "");
    if (!cand0.empty()) {
      ahdb::Stmt cq("SELECT 1 FROM candidate WHERE id=?");
      cq.bind(1, cand0);
      if (!cq.step()) {
        ahbiz::respond_error(
            res, ahbiz::make_error(404, "ACC-404-001", "候选不存在：" + cand0,
                                   {"GET /api/v1/candidates?project=<项目> 查看可用候选",
                                    "确认候选 ID 与项目是否对应"}));
        return;
      }
    }
  }

  Actor actor;
  Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    const Json query = ahbiz::query_to_json(req, {"project", "project_id", "candidate",
                                                  "candidate_id"});
    std::string project = query["project"].as_string();
    if (project.empty()) project = query["project_id"].as_string();
    std::string candidate = query["candidate"].as_string();
    if (candidate.empty()) candidate = query["candidate_id"].as_string();

    if (project.empty()) {
      error = ahbiz::make_error(422, "ACC-422-001", "缺少 project",
                                {"在查询串中提供 project（项目 ID，如 ENG）"});
      ahbiz::respond_error(res, error);
      return;
    }
    if (!ahbiz::in_project(actor, project)) {
      error = ahbiz::make_error(404, "ACC-404-001", "项目不存在或无权访问",
                                {"确认 token 的 projects 是否包含该 project"});
      ahbiz::respond_error(res, error);
      return;
    }
    if (candidate.empty()) {
      error = ahbiz::make_error(422, "ACC-422-001", "缺少 candidate",
                                {"在查询串中提供 candidate（候选版本 ID，如 C-ENG-101）"});
      ahbiz::respond_error(res, error);
      return;
    }

    const Admission adm =
        compute_admission(project, candidate, actor.user_id, actor.role);
    Json items = Json::array();
    for (size_t i = 0; i < adm.items.size(); ++i) {
      items.push_back(item_to_json(adm.items[i], i));
    }
    Json blockers = Json::array();
    for (const auto& fix : adm.fixes) blockers.push_back(Json(fix));

    Json data = Json::object();
    data.set("project", Json(project));
    data.set("candidate", Json(candidate));
    data.set("candidate_version", Json(adm.candidate.version));
    data.set("candidate_sha256", Json(adm.candidate.sha256));
    data.set("candidate_status", Json(adm.candidate.status));
      // 已签字的候选不再 signable（WB2-10）：否则界面会诱导重复签字（后端会 409，但提示误导）
  bool already_signed = false;
  {
    ahdb::Stmt sq("SELECT 1 FROM signature WHERE candidate_id=? LIMIT 1");
    sq.bind(1, candidate);
    already_signed = sq.step();
  }
  data.set("signable", Json(adm.ok && !already_signed));
  data.set("already_signed", Json(already_signed));
    data.set("checked_at", Json(now_iso()));
    data.set("signer_user_id", Json(actor.user_id));
    data.set("signer_role", Json(actor.role));
    data.set("read_only", Json(actor.role == "client"));
    data.set("items", items);
    data.set("blockers", blockers);
    data.set("basis", adm.basis);
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    error = ahbiz::make_error(500, "ACC-500-001", std::string("准入计算失败：") + e.what(),
                              {"查看服务端日志", "确认数据库可读"});
    ahbiz::respond_error(res, error);
  }
}

std::string new_signature_id() {
  for (int attempt = 0; attempt < 20; ++attempt) {
    const std::string id = "SIG-" + ah::random_hex(4);
    ahdb::Stmt st("SELECT 1 FROM signature WHERE id=? LIMIT 1");
    st.bind(1, id);
    if (!st.step()) return id;
  }
  throw std::runtime_error("无法生成签字 ID");
}

// 001 旧列 evidence_hash 的语义：该候选全部证据 sha 的清单哈希（内容寻址，可复算）
std::string evidence_manifest_hash(const std::string& candidate) {
  ahdb::Stmt st("SELECT sha256 FROM evidence WHERE candidate_id=? ORDER BY sha256");
  st.bind(1, candidate);
  std::string text;
  while (st.step()) {
    text += st.text(0);
    text += "\n";
  }
  return ah::sha256_hex(text);
}

std::string audit_tail_hash() {
  ahdb::Stmt st("SELECT hash FROM audit_event ORDER BY seq DESC LIMIT 1");
  if (st.step()) {
    const std::string h = st.text(0);
    if (h.size() == 64) return h;
  }
  return std::string(64, '0');
}

void handle_create(const httplib::Request& req, httplib::Response& res) {
  Actor actor;
  Error error;
  if (!auth_actor(req, actor, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  // 签字权只给验收方（qs）与平台管理员（admin）。
  // 外部角色（dev/bb/wb）不得给自己或被验收物签字——这是"不可自证"的底线，
  // 否则开发 AI 满足前置条件后即可自行放行（接入测试实测存在此缺口）。
  if (actor.role != "admin" && actor.role != "qs") {
    const bool is_client = (actor.role == "client");
    error = ahbiz::make_error(
        403, "ACC-403-002",
        is_client ? "甲方只读：不能签字" : "当前角色无签字权：仅 qs/admin 可签字（外部角色不得自证）",
        {"用验收方（qs）或平台管理员（admin）账号签字",
         is_client ? "甲方可以查看准入条件与历史签字"
                   : "开发/黑盒/白盒只负责提交与复验材料，结论由验收方签署",
         "签字记录写入后不可覆盖（append-only），请确认结论再提交"});
    ahbiz::respond_error(res, error);
    return;
  }
  Json body;
  if (!ahbiz::read_json_body(req, body, error)) {
    ahbiz::respond_error(res, error);
    return;
  }
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    std::string project = body["project"].as_string();
    if (project.empty()) project = body["project_id"].as_string();
    std::string candidate = body["candidate"].as_string();
    if (candidate.empty()) candidate = body["candidate_id"].as_string();
    const std::string kind = body["kind"].string_or("accept");
    const std::string verdict = body["verdict"].string_or("pass");
    const std::string note = ahbiz::trim_copy(body["note"].as_string());

    if (ahbiz::is_blank(project)) {
      error = ahbiz::make_error(422, "ACC-422-001", "缺少 project",
                                {"在请求体中提供 project（项目 ID，如 ENG）"});
      ahbiz::respond_error(res, error);
      return;
    }
    if (!ahbiz::in_project(actor, project)) {
      error = ahbiz::make_error(404, "ACC-404-001", "项目不存在或无权访问",
                                {"确认 token 的 projects 是否包含该 project"});
      ahbiz::respond_error(res, error);
      return;
    }
    if (ahbiz::is_blank(candidate)) {
      error = ahbiz::make_error(422, "ACC-422-001", "缺少 candidate",
                                {"在请求体中提供 candidate（候选版本 ID）"});
      ahbiz::respond_error(res, error);
      return;
    }
    if (kind != "accept" && kind != "reject") {
      error = ahbiz::make_error(422, "ACC-422-001", "kind 非法",
                                {"kind 只能是 accept / reject"});
      ahbiz::respond_error(res, error);
      return;
    }
    // kind 与 verdict 必须自洽（WB2-03）：否则可以用 accept+fail 绕过准入却落成 accept
    if ((kind == "accept") != (verdict == "pass")) {
      error = ahbiz::make_error(422, "ACC-422-012", "kind 与 verdict 不一致",
                                {"accept 只能配 pass", "reject 只能配 fail"});
      ahbiz::respond_error(res, error);
      return;
    }
    if (verdict != "pass" && verdict != "fail") {
      error = ahbiz::make_error(422, "ACC-422-001", "verdict 非法",
                                {"verdict 只能是 pass / fail（结论由服务端重算，前端传值只做声明）"});
      ahbiz::respond_error(res, error);
      return;
    }

    // 1) 服务端重算准入条件（不信任前端传的 verdict）
    //    放行（accept/pass）必须满足全部准入；
    //    拒绝（reject/fail）恰恰是因为准入不通过，不能再用准入把它挡住——
    //    否则"拒绝放行"这个结论永远记录不下来。拒绝仍保存 basis 快照，便于追溯当时状态。
  {
    std::string quota_err;
    if (!check_quota(actor.tenant_id, "signature", 1, quota_err)) {
      ahbiz::Error qerr = ahbiz::make_error(429, "ACC-429-001", quota_err, {});
      ahbiz::respond_error(res, qerr);
      return;
    }
  }
    Admission adm = compute_admission(project, candidate, actor.user_id, actor.role);
    const bool is_reject = (kind == "reject" || verdict == "fail");
    if (!adm.ok && !is_reject) {
      error = ahbiz::make_error(
          422, "ACC-422-009",
          "签字前置校验未通过（服务端重算：" + std::to_string(adm.fixes.size()) +
              " / " + std::to_string(adm.items.size()) + " 项不满足）",
          adm.fixes);
      ahbiz::respond_error(res, error);
      return;
    }
    if (!adm.ok && is_reject) {
      // 记录拒绝时，把不满足项写进 basis，作为拒绝依据
      {
        // ahbiz::Json 的数组接口是 array()/push_back()，与 ah::Json 不同名
        Json arr = Json::array();
        for (const auto& f : adm.fixes) arr.push_back(Json(f));
        adm.basis.set("reject_reasons", arr);
        adm.basis.set("reject_reason_count", Json(static_cast<int64_t>(adm.fixes.size())));
      }
    }

    // 2) 同一候选重复签字 → 409
    {
      ahdb::Stmt dup("SELECT id FROM signature WHERE candidate_id=? LIMIT 1");
      dup.bind(1, candidate);
      if (dup.step()) {
        const std::string existing = dup.text(0);
        error = ahbiz::make_error(
            409, "ACC-409-002", "该候选已有签字记录：" + existing + "（签字是 append-only）",
            {"签字记录不可覆盖：如需新结论，请登记新候选版本并重新签字",
             "GET /api/v1/signatures?project=" + project + "&candidate=" + candidate +
                 " 查看既有记录"});
        ahbiz::respond_error(res, error);
        return;
      }
    }

    // 3) 落库：basis_json 存计算快照
    const std::string id = new_signature_id();
    const std::string signed_at = now_iso();
    const std::string basis_text = adm.basis.dump();

    std::set<std::string> cols = table_columns("signature");
    std::string names =
        "id,project_id,candidate_id,kind,verdict,basis_json,signer_user_id,signer_role,"
        "note,signed_at";
    std::string marks = "?,?,?,?,?,?,?,?,?,?";
    std::vector<std::string> values = {id,          project,     candidate,
                                       kind,        verdict,     basis_text,
                                       actor.user_id, actor.role, note,
                                       signed_at};

    // 001 旧表的 NOT NULL 列（无默认值）：有就填，保证旧库也能写
    if (cols.count("role")) {
      names += ",role";
      marks += ",?";
      values.push_back(actor.role);
    }
    if (cols.count("evidence_hash")) {
      names += ",evidence_hash";
      marks += ",?";
      values.push_back(evidence_manifest_hash(candidate));
    }
    if (cols.count("binding_hash")) {
      names += ",binding_hash";
      marks += ",?";
      values.push_back(ah::sha256_hex(project + "|" + candidate + "|" +
                                     adm.candidate.sha256));
    }
    if (cols.count("audit_tail_hash")) {
      names += ",audit_tail_hash";
      marks += ",?";
      values.push_back(audit_tail_hash());
    }
    if (cols.count("declared")) {
      names += ",declared";
      marks += ",?";
      std::string declared = kind + "/" + verdict;
      if (!note.empty()) declared += "：" + note;
      if (declared.size() > 500) declared.resize(500);
      values.push_back(declared);
    }
    if (cols.count("mode")) {
      names += ",mode";
      marks += ",'single'";
    }
    if (cols.count("at")) {
      names += ",at";
      marks += ",?";
      values.push_back(signed_at);
    }
    if (cols.count("status")) {
      names += ",status";
      marks += ",'active'";
    }

    {
      ahdb::Stmt ins("INSERT INTO signature(" + names + ") VALUES(" + marks + ")");
      int idx = 1;
      for (const auto& v : values) ins.bind(idx++, v);
      ins.step();
    }

    // 4) 审计：detail 只放 token_id / signature_id / candidate / basis 摘要，
    //    不放任何口令或令牌原文。
    Json summary = Json::object();
    summary.set("open_p0", Json(adm.basis["open_p0"].as_int()));
    summary.set("submitted_unverified", Json(adm.basis["submitted_unverified"].as_int()));
    summary.set("evidence_total_candidate",
                Json(adm.basis["evidence_total_candidate"].as_int()));
    summary.set("submit_evidence_missing",
                Json(adm.basis["submit_evidence_missing"].as_int()));
    summary.set("candidate_sha256", Json(adm.candidate.sha256));
    summary.set("candidate_status", Json(adm.candidate.status));
    summary.set("computed_at", Json(adm.basis["computed_at"].as_string()));

    Json detail = Json::object();
    detail.set("token_id", Json(actor.token_id));
    detail.set("signature_id", Json(id));
    detail.set("project", Json(project));
    detail.set("candidate", Json(candidate));
    detail.set("kind", Json(kind));
    detail.set("verdict", Json(verdict));
    detail.set("basis_summary", summary);

    std::string audit_err;
    if (!ahdb::append_audit(actor.user_id, actor.role, "signature.created", id,
                            detail.dump(), audit_err)) {
      // 有签字必须有审计：审计写失败就把这条删掉，绝不留下无法追溯的签字
      try {
        ahdb::Stmt del("DELETE FROM signature WHERE id=?");
        del.bind(1, id);
        del.step();
      } catch (const std::exception&) {
      }
      error = ahbiz::make_error(500, "ACC-500-001",
                                "签字审计写入失败，已回滚：" + audit_err,
                                {"查看服务端日志", "确认数据库可写后重试"});
      ahbiz::respond_error(res, error);
      return;
    }

    Json data = Json::object();
    data.set("id", Json(id));
    data.set("project", Json(project));
    data.set("project_id", Json(project));
    data.set("candidate", Json(candidate));
    data.set("candidate_id", Json(candidate));
    data.set("candidate_version", Json(adm.candidate.version));
    data.set("kind", Json(kind));
    data.set("verdict", Json(verdict));
    data.set("note", Json(note));
    data.set("signer_user_id", Json(actor.user_id));
    data.set("signer_role", Json(actor.role));
    data.set("signed_at", Json(signed_at));
    data.set("basis", adm.basis);
    data.set("basis_json", Json(basis_text));
    ahbiz::respond_ok(res, data);
  } catch (const std::exception& e) {
    error = ahbiz::make_error(500, "ACC-500-001", std::string("签字失败：") + e.what(),
                              {"查看服务端日志", "确认数据库可写"});
    ahbiz::respond_error(res, error);
  }
}

}  // namespace

void mount_signature(httplib::Server& svr) {
  // 已有库（001 建过旧 signature 表）在这里做一次幂等对齐，幂等见 ensure_schema()
  try {
    std::lock_guard<std::recursive_mutex> lock(ahdb::mutex());
    ensure_schema();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[signature] 结构对齐失败：%s\n", e.what());
  }

  svr.Get("/api/v1/signatures/precheck", handle_precheck);
  svr.Get("/api/v1/signatures", handle_list);
  svr.Post("/api/v1/signatures", handle_create);
}
