// 审计查询（GET /api/v1/audit 与 /audit/verify）
// 只提供 mount 函数；路由内部自行鉴权。不要改 main.cpp / CMakeLists。
#pragma once
#include "httplib.h"

void mount_audit(httplib::Server& svr);
