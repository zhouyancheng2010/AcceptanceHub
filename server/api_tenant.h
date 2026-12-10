// 租户管理（创建/成员/切换）
// 只提供 mount 函数；路由内部自行鉴权。不要改 main.cpp / CMakeLists。
#pragma once
#include "httplib.h"

void mount_tenant(httplib::Server& svr);
