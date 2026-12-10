@echo off
rem SpanCOM OPC Tunneler: build and test both variants with one command.
rem
rem   build.cmd           legacy + modern: configure, build, test; then both
rem                       static-analysis builds
rem   build.cmd full      as above, plus the AddressSanitizer build and tests
rem   build.cmd ci        the same on a GitHub-hosted runner (Visual Studio 2022
rem                       generator; see ADR-0004)
rem
rem Exit code 0 only when every step succeeded.

setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

set "MODE=%~1"
if "%MODE%"=="" set "MODE=local"

rem Find CMake: on PATH, else the copy bundled with Visual Studio.
where cmake >nul 2>nul
if errorlevel 1 (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if not exist "!VSWHERE!" (
    echo ERROR: CMake not found and vswhere.exe is missing. Install Visual Studio Build Tools.
    exit /b 2
  )
  for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath`) do set "VSDIR=%%i"
  if not defined VSDIR (
    echo ERROR: no Visual Studio installation with the CMake component found.
    exit /b 2
  )
  set "PATH=!VSDIR!\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;!PATH!"
)
cmake --version | findstr /b "cmake"

rem The modern build's 32-bit parts (modern-com32, ADR-0026) are built first:
rem the tests of both builds use its 32-bit in-process test server.
if /i "%MODE%"=="ci" (
  set "TESTED=ci-modern-com32 ci-legacy ci-modern"
  set "ANALYZED=ci-legacy-analyze ci-modern-com32-analyze ci-modern-analyze"
) else (
  set "TESTED=modern-com32 legacy modern"
  set "ANALYZED=legacy-analyze modern-com32-analyze modern-analyze"
  if /i "%MODE%"=="full" set "TESTED=modern-com32 legacy modern modern-asan"
)

for %%p in (%TESTED%) do (
  echo.
  echo ===== %%p: configure, build, test
  cmake --preset %%p || goto :failed
  cmake --build --preset %%p || goto :failed
  ctest --preset %%p || goto :failed
)

for %%p in (%ANALYZED%) do (
  echo.
  echo ===== %%p: static analysis build
  cmake --preset %%p || goto :failed
  cmake --build --preset %%p || goto :failed
)

echo.
echo ALL STEPS PASSED (%MODE%)
exit /b 0

:failed
echo.
echo BUILD OR TEST FAILED - see the output above.
exit /b 1
