@echo off
chcp 65001 >nul
cd /d "%~dp0"
echo ============================================
echo  校验项目基线
echo ============================================
python -X utf8 scripts\check-standards-baseline.py
echo.
echo ---- 媒体门禁 ----
python -X utf8 scripts\check-media-matrix.py
echo.
echo ---- 结构强校验（18 项）----
python -X utf8 scripts\check-traceability.py
echo.
echo 说明：任一门禁失败即阻断交接。
pause
