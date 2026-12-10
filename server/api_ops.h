// 运维面（备份/健康/自检）
// 只提供 mount 函数；路由内部自行鉴权。不要改 main.cpp / CMakeLists。
#pragma once
#include "httplib.h"

void mount_ops(httplib::Server& svr);
