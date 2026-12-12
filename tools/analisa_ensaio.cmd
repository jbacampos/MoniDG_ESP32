@echo off
rem ---------------------------------------------------------------------------
rem Wrapper do analisa_ensaio.ps1.
rem
rem Chama o PowerShell com -ExecutionPolicy Bypass apenas para ESTE processo
rem (a politica da maquina nao muda) e usa o pwsh (7) quando ele esta instalado.
rem
rem Uso: tools\analisa_ensaio.cmd [-Log arquivo]
rem ---------------------------------------------------------------------------
setlocal
set "PSH=powershell.exe"
where pwsh >nul 2>nul
if not errorlevel 1 set "PSH=pwsh.exe"
"%PSH%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0analisa_ensaio.ps1" %*
exit /b %ERRORLEVEL%
