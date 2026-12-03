@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" %*
if errorlevel 1 (
  echo.
  echo A instalacao nao terminou. Leia a mensagem acima.
  pause
  exit /b 1
)
echo.
echo Instalacao concluida. Execute start.bat para abrir a Hub.
pause
