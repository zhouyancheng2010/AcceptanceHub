@echo off
rem ============================================================
rem  AcceptanceHub 便携版启动器（免安装，双击即可）
rem  1) 选空闲端口  2) 起后端 127.0.0.1  3) 起 nginx 托管前端
rem  4) 打开浏览器  5) 按回车/关窗口即停止，并提示如何停止
rem  不写注册表、不需要管理员；只监听 127.0.0.1
rem ============================================================
chcp 65001 >nul
setlocal
cd /d "%~dp0"

if not exist "accepthub-server.exe" (
  echo [错误] 当前目录缺少 accepthub-server.exe，请确认已完整解压。
  pause
  exit /b 2
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0启动.ps1" %*
set "RC=%ERRORLEVEL%"

echo.
if not "%RC%"=="0" (
  echo [错误] 启动失败（退出码 %RC%）。日志：data\logs\
  echo        常见原因：端口被占用、杀毒软件拦截、未完整解压。
  pause
)
endlocal & exit /b %RC%
