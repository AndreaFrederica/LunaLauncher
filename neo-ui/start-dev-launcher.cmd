@echo off
setlocal
cd /d "%~dp0"

echo [Luna NeoUI] Starting live HMR dev server + real Tauri launcher...
echo [Luna NeoUI] DevTools enabled by default (set LUNA_NEO_DEVTOOLS=0 to disable).
echo.

call pnpm dev:launcher %*
set EXIT_CODE=%ERRORLEVEL%

if not "%EXIT_CODE%"=="0" (
  echo.
  echo [Luna NeoUI] Exited with code %EXIT_CODE%.
  pause
)
exit /b %EXIT_CODE%
