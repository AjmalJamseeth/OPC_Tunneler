@echo off
rem SpanCOM OPC Tunneler - review M-09 lab facts (read only, no administrator
rem rights needed): which COM access permission a SpanCOM service gets on
rem this computer. Run after "build.cmd" has passed:
rem     tests\service\run-m09-facts.cmd
rem Paste the output to the next session.

setlocal EnableExtensions
cd /d "%~dp0..\.."
set "EXE=build\modern\tests\service\Release\spancom_service_tests.exe"
if not exist "%EXE%" set "EXE=build\legacy\tests\service\Release\spancom_service_tests.exe"
if not exist "%EXE%" (
  echo ERROR: run build.cmd first.
  exit /b 2
)
"%EXE%" manual.m09_com_security_facts
