// 签字与放行（WB-05：签字与可放行结论必须服务端化）
// 只提供 mount 函数；路由内部自行鉴权。不要改 main.cpp / CMakeLists。
#pragma once
#include "httplib.h"

void mount_signature(httplib::Server& svr);
