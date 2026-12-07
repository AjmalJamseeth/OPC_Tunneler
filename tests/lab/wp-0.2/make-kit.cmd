@echo off
rem Builds the WP-0.2 lab kit in dist\wp02-lab-kit from the current build
rem output. Run build.cmd first. Signs the kit copies with a throw-away test
rem certificate (sign-test.ps1) so that the code-signature check has
rem something to check. See README.md.
setlocal EnableExtensions
set "ROOT=%~dp0..\..\.."
set "KIT=%ROOT%\dist\wp02-lab-kit"
set "LEG=%ROOT%\build\legacy\src\transport\tls_trial\Release\spancom-tlstrial.exe"
set "MOD=%ROOT%\build\modern\src\transport\tls_trial\Release\spancom-tlstrial.exe"

if not exist "%LEG%" ( echo ERROR: %LEG% missing - run build.cmd first & exit /b 1 )
if not exist "%MOD%" ( echo ERROR: %MOD% missing - run build.cmd first & exit /b 1 )

if exist "%KIT%" rmdir /s /q "%KIT%"
mkdir "%KIT%\legacy" "%KIT%\modern" || exit /b 1
copy /y "%LEG%" "%KIT%\legacy\" >nul || exit /b 1
copy /y "%MOD%" "%KIT%\modern\" >nul || exit /b 1
copy /y "%~dp0run-trial.cmd" "%KIT%\" >nul || exit /b 1
copy /y "%~dp0README.md" "%KIT%\" >nul || exit /b 1
copy /y "%ROOT%\third_party\mbedtls\LICENSE" "%KIT%\LICENSE-MbedTLS.txt" >nul || exit /b 1

rem Windows PowerShell 5.1 must not inherit the module path of PowerShell 7.
set "PSModulePath="
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0sign-test.ps1" -Kit "%KIT%" || exit /b 1

echo.
echo Kit ready: %KIT%
dir /s /b "%KIT%"
exit /b 0
