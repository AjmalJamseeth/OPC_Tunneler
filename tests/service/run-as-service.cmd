@echo off
rem SpanCOM OPC Tunneler - WP-2.11 service-mode run (TUN-002, REL-009).
rem
rem Run in a command prompt opened with "Run as administrator", after
rem "build.cmd" has passed:
rem     tests\service\run-as-service.cmd
rem It installs spancom.exe as a test service named SpanComTest, starts it,
rem links a console host to it, checks the Windows recovery actions, and
rem removes the service again; then the same through "spancom service install,
rem start, status, stop, remove" (WP-4.1); then the firewall rule is applied,
rem read back and removed (TC-502, WP-4.3); then the setup program installs,
rem upgrades and removes the product with its service (TC-603, WP-5.2). About
rem three minutes. Both builds are run.

setlocal EnableExtensions
cd /d "%~dp0..\.."

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: this needs administrator rights. Open the command prompt with
  echo "Run as administrator" and run it again.
  exit /b 2
)

set "RC=0"
for %%v in (legacy modern) do (
  if exist "build\%%v\tests\service\Release\spancom_service_tests.exe" (
    echo ===== %%v build
    "build\%%v\tests\service\Release\spancom_service_tests.exe" manual.as_windows_service
    if errorlevel 1 set "RC=1"
    "build\%%v\tests\service\Release\spancom_service_tests.exe" manual.cli_service_commands
    if errorlevel 1 set "RC=1"
    "build\%%v\tests\service\Release\spancom_service_tests.exe" manual.tc502_firewall_apply
    if errorlevel 1 set "RC=1"
    "build\%%v\tests\setup\Release\spancom_setup_tests.exe" manual.setup_as_administrator
    if errorlevel 1 set "RC=1"
  ) else (
    echo ===== %%v build: not built, skipped
  )
)
if "%RC%"=="0" (echo RESULT: PASS) else (echo RESULT: FAIL)
exit /b %RC%
