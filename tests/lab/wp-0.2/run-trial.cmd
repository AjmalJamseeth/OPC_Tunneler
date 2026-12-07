@echo off
rem Phase 0 lab run (WP-0.2 TLS trial, WP-0.5 COM trial): writes report-<COMPUTERNAME>.txt beside this script.
rem Changes nothing on the machine. See README.md.
setlocal EnableExtensions
cd /d "%~dp0"
set "REPORT=%~dp0report-%COMPUTERNAME%.txt"

echo Writing %REPORT% ...
> "%REPORT%" echo SpanCOM OPC Tunneler - WP-0.2 lab report
>> "%REPORT%" echo Date: %DATE% %TIME%
>> "%REPORT%" echo.
>> "%REPORT%" echo ===== ver
ver >> "%REPORT%" 2>&1
>> "%REPORT%" echo.
>> "%REPORT%" echo ===== systeminfo
systeminfo >> "%REPORT%" 2>&1

call :variant legacy
if /i "%PROCESSOR_ARCHITECTURE%"=="AMD64" call :variant modern
if /i "%PROCESSOR_ARCHITEW6432%"=="AMD64" call :variant modern

echo.
echo Done. Report: %REPORT%
type "%REPORT%" | findstr /b /c:"RESULT" /c:"=====" 
exit /b 0

:variant
set "EXE=%~dp0%1\spancom-tlstrial.exe"
>> "%REPORT%" echo.
>> "%REPORT%" echo ######## %1 build ########
if not exist "%EXE%" (
  >> "%REPORT%" echo ===== %1: program missing: %EXE%
  goto :eof
)
call :run %1 "info" info
call :run %1 "selftest default" selftest --expect pass
call :run %1 "selftest TLS 1.2" selftest --expect pass --tls 1.2
call :run %1 "selftest TLS 1.3" selftest --expect pass --tls 1.3
call :run %1 "refuses TLS 1.1" selftest --expect refused --raw-hello tls11
call :run %1 "refuses static RSA" selftest --expect refused --raw-hello rsa-kx
call :run %1 "refuses CBC" selftest --expect refused --raw-hello ecdhe-cbc
call :run %1 "refuses wrong pin" selftest --expect refused --client-wrong-pin
call :run %1 "refuses no client cert" selftest --expect refused --client-no-cert
call :run %1 "refuses no client cert TLS 1.2" selftest --expect refused --client-no-cert --tls 1.2
call :run %1 "code signature" verify-signature
set "EXE=%~dp0%1\spancom-comtrial.exe"
if not exist "%EXE%" (
  >> "%REPORT%" echo ===== %1: program missing: %EXE%
  goto :eof
)
call :run %1 "COM trial, per user" selftest
net session >nul 2>&1
if errorlevel 1 (
  >> "%REPORT%" echo.
  >> "%REPORT%" echo ===== COM trial, service started by COM: SKIPPED - not run as administrator
) else (
  call :run %1 "COM trial, service started by COM" service-selftest
)
goto :eof

:run
set "LABEL=%~2"
shift
shift
>> "%REPORT%" echo.
>> "%REPORT%" echo ===== %LABEL% [%EXE%]
"%EXE%" %1 %2 %3 %4 %5 %6 %7 >> "%REPORT%" 2>&1
>> "%REPORT%" echo exit code: %ERRORLEVEL%
goto :eof
