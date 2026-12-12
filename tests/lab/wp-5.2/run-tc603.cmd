@echo off
rem SpanCOM OPC Tunneler - TC-603 lab run (WP-5.2): install, upgrade,
rem uninstall, silent with configuration, portable, on one target computer.
rem
rem Copy to the target, into one folder: this script, the setup program of
rem the build for that computer (spancom-setup-<version>-legacy-x86.exe or
rem -modern-x64.exe, renamed to spancom-setup.exe), and a configuration file
rem site.json for that computer (spancom config export on a configured node).
rem Open a command prompt with "Run as administrator" in that folder and run:
rem     run-tc603.cmd
rem About two minutes. It prints PASS or FAIL per step and writes tc603.log;
rem send that file to the next session. Nothing else on the computer is touched;
rem it refuses to run where SpanCOM OPC Tunneler is already installed.

setlocal EnableExtensions
cd /d "%~dp0"
set "LOG=%~dp0tc603.log"
set "RC=0"
> "%LOG%" echo TC-603 on %COMPUTERNAME%
ver >> "%LOG%"

net session >nul 2>&1 || (echo ERROR: run this from a prompt opened with "Run as administrator". & exit /b 2)
if not exist spancom-setup.exe (echo ERROR: spancom-setup.exe is not in this folder. & exit /b 2)
if not exist site.json (echo ERROR: site.json is not in this folder. & exit /b 2)
sc query SpanComTunneler >nul 2>&1 && (echo ERROR: SpanCOM OPC Tunneler is already installed here; this test does not touch it. & exit /b 2)

set "DIR=%ProgramFiles%\SpanCOM OPC Tunneler"
set "KEY=HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\SpanCOM OPC Tunneler"

call :step "1 silent install with configuration" spancom-setup.exe /S /CONFIG="%~dp0site.json" /LOG="%~dp0setup1.log"
call :check "1a service installed and running" "sc query SpanComTunneler | findstr RUNNING"
call :check "1b Programs and Features entry" "reg query ""%KEY%"" /v DisplayVersion"
call :check "1c Start-menu entry" "dir ""%ProgramData%\Microsoft\Windows\Start Menu\Programs\SpanCOM OPC Tunneler.lnk"" 2>nul || dir ""%ALLUSERSPROFILE%\Start Menu\Programs\SpanCOM OPC Tunneler.lnk"""
call :step "2 upgrade over the installed version" spancom-setup.exe /S /LOG="%~dp0setup2.log"
call :check "2a service running again" "sc query SpanComTunneler | findstr RUNNING"
call :step "3 silent uninstall" "%DIR%\spancom-setup.exe" /UNINSTALL /S /LOG="%~dp0setup3.log"
call :absent "3a service gone" "sc query SpanComTunneler"
call :absent "3b entry gone" "reg query ""%KEY%"""
call :absent "3c program folder gone" "dir ""%DIR%"""
call :step "4 portable unpack" spancom-setup.exe /S /PORTABLE /D="%~dp0portable" /LOG="%~dp0setup4.log"
call :check "4a programs unpacked" "dir ""%~dp0portable\spancom.exe"""
call :absent "4b no entry" "reg query ""%KEY%"""
call :check "4c the unpacked program runs" """%~dp0portable\spancom.exe"" version"
rmdir /s /q "%~dp0portable" 2>nul
type setup1.log setup2.log setup3.log setup4.log >> "%LOG%" 2>nul
if "%RC%"=="0" (echo RESULT: PASS) else (echo RESULT: FAIL)
>> "%LOG%" (if "%RC%"=="0" (echo RESULT: PASS) else (echo RESULT: FAIL))
exit /b %RC%

:step
set "NAME=%~1"
shift
%1 %2 %3 %4 %5 %6
if errorlevel 1 (set "RC=1" & echo FAIL %NAME% & >> "%LOG%" echo FAIL %NAME%) else (echo PASS %NAME% & >> "%LOG%" echo PASS %NAME%)
exit /b 0

:check
cmd /c "%~2" >nul 2>&1
if errorlevel 1 (set "RC=1" & echo FAIL %~1 & >> "%LOG%" echo FAIL %~1) else (echo PASS %~1 & >> "%LOG%" echo PASS %~1)
exit /b 0

:absent
cmd /c "%~2" >nul 2>&1
if errorlevel 1 (echo PASS %~1 & >> "%LOG%" echo PASS %~1) else (set "RC=1" & echo FAIL %~1 & >> "%LOG%" echo FAIL %~1)
exit /b 0
