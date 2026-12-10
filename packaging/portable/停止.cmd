@echo off
rem ============================================================
rem  AcceptanceHub 便携版停止器
rem  用于「启动窗口已被直接关掉，但 nginx/后端还在跑」的情况。
rem  实现放在 启动.ps1 -StopOnly，两边共用同一套路径推导
rem  （解压路径含中文时 nginx 跑在 ASCII 运行目录，这里也能找对）。
rem ============================================================
chcp 65001 >nul
setlocal
cd /d "%~dp0"

if not exist "启动.ps1" (
  echo [错误] 当前目录缺少 启动.ps1，请确认已完整解压。
  pause
  exit /b 2
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0启动.ps1" -StopOnly
echo [stop] 完成。数据仍在 data\ 目录（删除前请先停止服务）。
pause
