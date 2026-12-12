@echo off
rem SpanCOM OPC Tunneler - TC-211 with two real Windows accounts (WP-3.2).
rem
rem Before: a client-side node running (service or console) with a remote,
rem and the server-side node exposing a server read-write; a second local
rem Windows user on the client-side computer.
rem
rem Usage, in a command prompt on the client-side computer:
rem     tests\service\run-tc211-two-accounts.cmd <local progid> <item> <second user>
rem for example
rem     tests\service\run-tc211-two-accounts.cmd SpanCOM.TestSim.Remote Writable.Int4 %COMPUTERNAME%\opctest
rem
rem It writes 4711 as you, then 4712 as the second user (Windows asks for that
rem user's password), using "spancom test write --enable-write" (WP-4.9).
rem Then look at data\audit.log on the server-side node: the two records for
rem the item must name the two accounts.

setlocal EnableExtensions
if "%~3"=="" (
  echo usage: %~nx0 ^<local progid^> ^<item^> ^<second user^>
  exit /b 2
)
cd /d "%~dp0..\.."
set "SPANCOM=%CD%\build\modern\src\service\Release\spancom.exe"
if not exist "%SPANCOM%" set "SPANCOM=%CD%\build\legacy\src\service\Release\spancom.exe"
if not exist "%SPANCOM%" set "SPANCOM=spancom.exe"

echo === 1. write 4711 as %USERDOMAIN%\%USERNAME%
"%SPANCOM%" test write --server %1 --item %2 --value 4711 --enable-write
echo.
echo === 2. write 4712 as %3 (Windows asks for the password)
runas /user:%3 "\"%SPANCOM%\" test write --server %1 --item %2 --value 4712 --enable-write"
echo.
echo === 3. On the server-side node, show the audit records of the item, for example:
echo     findstr /c:"item=%2" "C:\ProgramData\SpanCOM OPC Tunneler\data\audit.log"
echo The record with value=4711 must name %USERDOMAIN%\%USERNAME%, the one with value=4712 must name %3.
echo Paste both lines to the next session.
