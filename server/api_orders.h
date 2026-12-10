// api_orders.h — 工单路由挂载入口（D1 契约 §3）
#pragma once

#include "third_party/httplib.h"

void mount_orders(httplib::Server& svr);
