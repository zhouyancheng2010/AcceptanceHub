// 项目画像（扩展包/形态基线/能力/部署登记，服务端持久化）
// 只提供 mount 函数；路由内部自行鉴权。不要改 main.cpp / CMakeLists。
#pragma once
#include "httplib.h"

void mount_profile(httplib::Server& svr);
