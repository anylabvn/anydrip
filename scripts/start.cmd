@echo off
setlocal
cd /d "%~dp0.."
set "ANYDRIP_BIN=%CD%\out\build\anydrip.exe"
node apps\supervisor\start.mjs
if errorlevel 1 pause
