@echo off
rem SpanCOM OPC Tunneler - WP-2.2 acceptance with administrator rights:
rem TC-301 (registration seen machine-wide; removed with the remote) and
rem TC-302 (COM starts the stopped service when a client connects).
rem
rem Run in a command prompt opened with "Run as administrator", after
rem "build.cmd" has passed:
rem     tests\facade\run-as-admin.cmd
rem It installs a test service named SpanComFacadeTest and removes it again.
rem About two minutes. Both builds are run.
rem
rem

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
    "build\%%v\tests\service\Release\spancom_service_tests.exe" manual.facade_tc301_tc302
    if errorlevel 1 set "RC=1"
  ) else (
    echo ===== %%v build: not built, skipped
  )
)
if "%RC%"=="0" (echo RESULT: PASS) else (echo RESULT: FAIL)
exit /b %RC%
