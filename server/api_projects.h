// api_projects.h — 项目 / 项目成员（授权）/ 候选版本 路由挂载入口（D2-01 + D2-02）
#pragma once

#include "third_party/httplib.h"

void mount_projects(httplib::Server& svr);
