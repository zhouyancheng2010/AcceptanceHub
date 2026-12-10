// tenant.h — 多租户边界（auth.cpp / store.cpp / api_tenant.cpp 共用）
//
// 语义（与 db/009_tenant.sql、docs/API契约 一致）：
//   * tenant 是最高层边界：项目属于租户（tenant_project），账号通过 tenant_member 进入租户。
//   * 越界一律 404（不是 403），避免用状态码探测别的租户是否存在。
//   * admin 是显式平台管理员（api_token.role = 'admin'），可跨租户；绝不靠"空列表"放行。
//
// 本头文件只声明，不内联任何表名/列名；SQL 实现集中在 api_tenant.cpp。
#pragma once

#include <string>
#include <vector>

namespace ahtenant {

// 缺省租户：存量数据与"未挂载项目"的归属
extern const char* const kDefaultTenantId;  // "T-DEFAULT"

// 租户 ID 规则：^T-[A-Z0-9_-]{2,20}$
extern const char* const kTenantIdPattern;
bool tenant_id_valid(const std::string& id);

// 幂等补齐 api_token.tenant_id 列（PRAGMA table_info 判断，缺列才 ALTER）。
// 009 是 SQL 脚本，无法在纯 SQL 里做条件 DDL，所以补列放在这里，启动时调用。
void ensure_schema();

// 令牌绑定的租户（读 api_token.tenant_id；缺列/空值/找不到都回退 T-DEFAULT）
std::string token_tenant_id(const std::string& token_id);

// 该账号当前有效的租户成员关系（tenant.status=active 且 tenant_member.deleted_at=''）
std::vector<std::string> active_tenant_ids(const std::string& user_id);

// 项目挂载的租户；返回空表示"未挂载"
std::vector<std::string> project_tenant_ids(const std::string& project_id);

// 项目的归属租户集合；未挂载时 = {T-DEFAULT}（存量兼容规则）
std::vector<std::string> project_scope(const std::string& project_id);

// 本次请求的有效租户范围：
//   * is_admin（显式平台管理员）→ 全部租户
//   * token_tenant 为显式非默认租户 → 仅该租户，且必须是当前有效成员（否则空集 = 全拒）
//   * token_tenant 为默认租户 → 该账号的全部有效成员租户；
//     一条成员关系都没有时回退 {T-DEFAULT}（兼容 D1/D2 存量账号与数据）
std::vector<std::string> effective_tenant_scope(const std::string& user_id,
                                                const std::string& token_tenant,
                                                bool is_admin);

// 项目是否落在给定租户范围内（白盒断言可直接调用）
bool project_visible(const std::string& project_id,
                     const std::vector<std::string>& tenant_scope);

// 把项目白名单收敛为「当前租户范围 ∩ 用户可访问」；scope 为空 → 空集（deny-by-default）
std::vector<std::string> narrow_projects(const std::vector<std::string>& projects,
                                         const std::vector<std::string>& tenant_scope);

// 给定租户范围内的全部项目（tenant_project 映射）。
// 语义：租户成员对本租户内的项目可见（"项目属于我的租户即可见"），
//       不需要逐个项目再授权；用于把租户范围展开成可见项目集合。
std::vector<std::string> projects_in_tenants(const std::vector<std::string>& tenants);

}  // namespace ahtenant
