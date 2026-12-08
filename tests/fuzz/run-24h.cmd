@echo off
rem SpanCOM OPC Tunneler - TC-114: 24 hours of fuzzing (WP-1.8).
rem
rem Run from a command prompt after "build.cmd full" has passed:
rem     tests\fuzz\run-24h.cmd
rem Every decoder that reads data from a peer or a file is fed mutated input
rem for 24 hours in the AddressSanitizer build, in 10-minute turns. The report
rem goes to tests\fuzz\results\fuzz-24h-<computer>-<date>.txt, with any input
rem that caused a finding. Commit the report (or give it to the next session).

setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0..\.."

set "DURATION=86400"
if not "%~1"=="" set "DURATION=%~1"

set "FUZZ=build\modern-asan\tests\fuzz\Debug\spancom-fuzz.exe"
if not exist "%FUZZ%" (
  echo ERROR: %FUZZ% not found. Run "build.cmd full" first.
  exit /b 2
)

rem The AddressSanitizer run-time DLL lives with the compiler.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
set /p VCVER=<"%VSDIR%\VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt"
set "PATH=%VSDIR%\VC\Tools\MSVC\%VCVER%\bin\Hostx64\x64;%PATH%"

rem A small quarantine keeps the memory-growth check meaningful.
set "ASAN_OPTIONS=quarantine_size_mb=4"

set "OUT=tests\fuzz\results"
for /f %%d in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmm"') do set "STAMP=%%d"
set "REPORT=%OUT%\fuzz-24h-%COMPUTERNAME%-%STAMP%.txt"

echo Fuzzing for %DURATION% seconds. Report: %REPORT%
echo Started %DATE% %TIME% on %COMPUTERNAME% > "%REPORT%"
"%FUZZ%" --target all --seconds %DURATION% --slice 600 --out "%OUT%" >> "%REPORT%" 2>&1
set "RC=%ERRORLEVEL%"
echo Finished %DATE% %TIME%, exit code %RC% >> "%REPORT%"
type "%REPORT%" | findstr /b /c:"RESULT"
exit /b %RC%
