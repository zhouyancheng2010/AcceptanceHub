// 配额与用量
//
// 对外契约（其它模块可直接 include 本头文件调用）：
//   bool check_quota(const std::string& tenant_id, const std::string& metric,
//                    long long delta, std::string& err);
//     - 返回 true 表示未超限；false 表示超限（或参数/存储错误）。
//     - err 为可读原因 + 逐条 fixes（换行分隔），可直接写进日志或 429 响应。
//     - metric 取值：project|order|evidence_mb|run|signature|api_calls_day。
//     - delta：本次写入将增加的用量（evidence_mb 以 MB 计，api_calls_day 以次计）。
//
// 约定：写接口必须在 create 前调用 check_quota；本模块另提供独立入口
//       POST /api/v1/quota/check 供尚未接入的模块先行联调。
#pragma once

#include <string>

#include "httplib.h"

// 返回 false 表示超限；err 里给出可读原因与 fixes。
bool check_quota(const std::string& tenant_id, const std::string& metric,
                 long long delta, std::string& err);

void mount_quota(httplib::Server& svr);
