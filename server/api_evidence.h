// api_evidence.h — 证据路由挂载入口（D1 契约 §6）
#pragma once

#include "third_party/httplib.h"

void mount_evidence(httplib::Server& svr);
