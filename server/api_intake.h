// api_intake.h — 测试资料路由挂载入口（D1 契约 §5）
#pragma once

#include "third_party/httplib.h"

void mount_intake(httplib::Server& svr);
