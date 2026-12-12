@echo off
rem ---------------------------------------------------------------------------
rem Wrapper do test_host.ps1 (harness host: compila em %TEMP% e executa).
rem
rem Chama o PowerShell com -ExecutionPolicy Bypass apenas para ESTE processo
rem (a politica da maquina nao muda) e usa o pwsh (7) quando ele esta instalado.
rem
rem Uso: tools\test_host.cmd [-Cxx "C:\caminho\g++.exe"] [-KeepExe]
rem ---------------------------------------------------------------------------
setlocal
set "PSH=powershell.exe"
where pwsh >nul 2>nul
if not errorlevel 1 set "PSH=pwsh.exe"
"%PSH%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0test_host.ps1" %*
exit /b %ERRORLEVEL%
