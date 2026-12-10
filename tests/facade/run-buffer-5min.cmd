@echo off
rem SpanCOM OPC Tunneler - TC-409 store-and-forward run, 5-minute cut (WP-3.3).
rem
rem A link is cut for 5 minutes while 10 subscribed items change 100 times a
rem second in all (30 000 changes). With the buffer on, every change from the
rem moment the break was detected must arrive afterwards, in order, with its
rem original timestamp, followed by live data.
rem
rem Run in an ordinary command prompt (no administrator rights needed), after
rem "build.cmd" has passed:
rem     tests\facade\run-buffer-5min.cmd
rem The line starting "TC-409" gives the counts. Send the whole output.

setlocal EnableExtensions
cd /d "%~dp0..\.."
set "EXE=build\modern\tests\facade\Release\spancom_facade_tests.exe"
if not exist "%EXE%" (
  echo ERROR: %EXE% not found. Run build.cmd first.
  exit /b 2
)
set "SPANCOM_TC409_SECONDS=300"
"%EXE%" facade.tc409_buffer_delivers_in_order
exit /b %ERRORLEVEL%
