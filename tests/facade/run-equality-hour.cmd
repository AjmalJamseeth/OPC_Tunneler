@echo off
rem SpanCOM OPC Tunneler - TC-315 equality run, one hour (WP-2.12).
rem
rem A scripted OPC client runs mixed operations against the test simulation
rem server, directly and through the tunnel, with a new script every few
rem seconds, for one hour. Every result line must be the same both ways.
rem
rem Run in an ordinary command prompt (no administrator rights needed),
rem after "build.cmd" has passed:
rem     tests\facade\run-equality-hour.cmd
rem The last line says how many scripts ran and how many differences were
rem found (it must be 0). Send the whole output.

setlocal EnableExtensions
cd /d "%~dp0..\.."
set "EXE=build\modern\tests\facade\Release\spancom_facade_tests.exe"
if not exist "%EXE%" (
  echo ERROR: %EXE% not found. Run build.cmd first.
  exit /b 2
)
"%EXE%" manual.tc315_equality_one_hour
exit /b %ERRORLEVEL%
