@echo off
rem SpanCOM OPC Tunneler - release files of both builds (WP-5.2, ADR-0045, ADR-0007).
rem
rem Run after "build.cmd full" has passed:
rem     installer\make-release.cmd
rem It copies the two setup programs into dist\ with their version and build in
rem the name, signs them when a code-signing certificate is configured, and
rem writes dist\SHA256SUMS.txt (on systems that cannot check a signature, the
rem manual tells the reader to compare these sums; ADR-0007).
rem
rem Signing (PLT-008): set SPANCOM_SIGN_THUMBPRINT to the certificate's
rem thumbprint (the certificate in the current user's store) and, if needed,
rem SPANCOM_SIGNTOOL to signtool.exe. Without them the files stay unsigned and
rem the script says so. The time-stamp server is the only network call.

setlocal EnableExtensions
cd /d "%~dp0.."

for /f "delims=" %%v in ('build\modern\src\service\Release\spancom.exe version') do set "FULL=%%v"
for /f "tokens=4" %%n in ("%FULL%") do set "VER=%%n"
if "%VER%"=="" (
  echo ERROR: build\modern was not built. Run build.cmd full first.
  exit /b 1
)
if not exist dist mkdir dist
copy /y "build\legacy\src\setup\Release\spancom-setup.exe" "dist\spancom-setup-%VER%-legacy-x86.exe" >nul || goto :failed
copy /y "build\modern\src\setup\Release\spancom-setup.exe" "dist\spancom-setup-%VER%-modern-x64.exe" >nul || goto :failed

if "%SPANCOM_SIGN_THUMBPRINT%"=="" (
  echo NOT SIGNED: no code-signing certificate configured ^(SPANCOM_SIGN_THUMBPRINT^). See ADR-0007.
) else (
  if "%SPANCOM_SIGNTOOL%"=="" set "SPANCOM_SIGNTOOL=signtool.exe"
  for %%f in (dist\spancom-setup-%VER%-*.exe) do (
    "%SPANCOM_SIGNTOOL%" sign /sha1 %SPANCOM_SIGN_THUMBPRINT% /fd sha256 /tr http://timestamp.digicert.com /td sha256 "%%f" || goto :failed
  )
)

> dist\SHA256SUMS.txt (
  for %%f in (dist\spancom-setup-%VER%-*.exe) do (
    for /f "skip=1 delims=" %%h in ('certutil -hashfile "%%f" SHA256 ^| findstr /v ":"') do echo %%h  %%~nxf
  )
)
type dist\SHA256SUMS.txt
echo Release files of version %VER% are in dist\.
exit /b 0

:failed
echo FAILED - see the output above.
exit /b 1
