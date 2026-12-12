@echo off
rem ---------------------------------------------------------------------------
rem Wrapper do captura_serial.ps1.
rem
rem Por que existe: por padrao o Windows bloqueia a execucao de .ps1
rem (ExecutionPolicy Restricted) e a mensagem do PowerShell 5.1 nao diz como
rem contornar. Este .cmd chama o PowerShell com -ExecutionPolicy Bypass apenas
rem para ESTE processo (a politica da maquina nao muda) e usa o pwsh (7) quando
rem ele esta instalado.
rem
rem Uso: tools\captura_serial.cmd -Seconds 120 [-Out arquivo] [-Reset]
rem ---------------------------------------------------------------------------
setlocal
set "PSH=powershell.exe"
where pwsh >nul 2>nul
if not errorlevel 1 set "PSH=pwsh.exe"
"%PSH%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0captura_serial.ps1" %*
exit /b %ERRORLEVEL%
