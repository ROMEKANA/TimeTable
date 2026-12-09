@echo off
setlocal
if not "%~1"=="" goto saved
echo 1. Build and deploy the current source
echo 2. Redeploy or roll back using a saved ZIP
choice /c 12 /n /m "Select 1 or 2 (Ctrl+C to cancel): "
if errorlevel 3 exit /b 1
if errorlevel 2 goto saved
if not errorlevel 1 exit /b 0
call "%~dp0deploy-production.bat"
exit /b %ERRORLEVEL%

:saved
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\deploy-production.ps1" -SavedZip %*
set "DEPLOY_EXIT=%ERRORLEVEL%"
if not "%DEPLOY_EXIT%"=="0" pause
exit /b %DEPLOY_EXIT%
