@echo off
chcp 65001 >nul
cd /d "%~dp0"
echo ============================================
echo  启用项目基线强校验
echo ============================================
git rev-parse --is-inside-work-tree >nul 2>&1
if errorlevel 1 (
  echo [错误] 当前目录不是 Git 仓库。
  echo 请先在项目根目录执行 git init，或把本文件夹内容放进已有 Git 项目。
  pause
  exit /b 1
)
git config core.hooksPath .githooks
echo [OK] 已启用 .githooks/pre-commit
python -X utf8 scripts\check-standards-baseline.py
echo.
pause
