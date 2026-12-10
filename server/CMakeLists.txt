# AcceptanceHub 后端（D1 骨架）
# 依赖全部 vendored 到 server/third_party/，构建不联网。
cmake_minimum_required(VERSION 3.20)
project(AcceptanceHubServer VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 静态 CRT：产物可直接拷到同架构机器运行（无需 VC 运行库）
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# 产物固定为 <build>/accepthub-server.exe（多配置生成器也不分子目录）
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
foreach(cfg Debug Release RelWithDebInfo MinSizeRel)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${cfg} "${CMAKE_BINARY_DIR}")
endforeach()

# ------------------------------------------------------------------ SQLite
add_library(sqlite3 STATIC third_party/sqlite3.c)
target_include_directories(sqlite3 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
target_compile_definitions(sqlite3 PRIVATE
  SQLITE_THREADSAFE=1
  SQLITE_OMIT_LOAD_EXTENSION=1
  SQLITE_DEFAULT_MEMSTATUS=0
)
if(MSVC)
  target_compile_options(sqlite3 PRIVATE /W0)
else()
  target_compile_options(sqlite3 PRIVATE -w)
endif()

# ------------------------------------------------------------------ 服务
set(AH_BUILD_ID "dev-local" CACHE STRING "Build ID injected by build script (DEP-B42)")
add_executable(accepthub-server
  main.cpp
  db.cpp
  auth.cpp
  util.cpp
  # D1 业务 API（工单/交接/测试资料/证据/复核）
  store.cpp
  api_orders.cpp
  api_intake.cpp
  api_evidence.cpp
  api_review.cpp
  api_projects.cpp
  api_signature.cpp
  api_profile.cpp
  api_audit.cpp
  api_tenant.cpp
  api_quota.cpp
  api_ops.cpp
)

target_include_directories(accepthub-server PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)
target_link_libraries(accepthub-server PRIVATE sqlite3)

if(WIN32)
  target_link_libraries(accepthub-server PRIVATE bcrypt ws2_32)
endif()

if(MSVC)
  target_compile_options(accepthub-server PRIVATE /W3 /utf-8 /EHsc /permissive-)
  target_compile_definitions(accepthub-server PRIVATE
    _CRT_SECURE_NO_WARNINGS
    WIN32_LEAN_AND_MEAN
    NOMINMAX
  )
endif()

# 构建 ID：同一次发布会把同一个值注入前后端（DEP-B42）
target_compile_definitions(accepthub-server PRIVATE "AH_BUILD_ID=\"${AH_BUILD_ID}\"")
