@echo off
setlocal

if not exist "%~dp0vendor\fundamental" goto :bootstrap
if not exist "%~dp0fun.exe" goto :bootstrap
goto :after_bootstrap

:bootstrap
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0bootstrap-fun.ps1"
if errorlevel 1 exit /b 1

:after_bootstrap

echo Running bootstrap fixture tests...
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0.github\scripts\test-bootstrap-fun.ps1"
IF %ERRORLEVEL% NEQ 0 ( echo FAILED: bootstrap fixture tests & exit /b 1 )

set TESTDIR=test-windows-amd64

if exist %TESTDIR% rmdir /s /q %TESTDIR%
mkdir %TESTDIR%
pushd %TESTDIR%

echo Testing Fundamental CLI on Windows AMD64...

echo Running cmd_init test...
..\fun.exe init
IF %ERRORLEVEL% NEQ 0 ( echo FAILED: init & popd & exit /b 1 )

echo Running cmd_version test...
..\fun.exe version
IF %ERRORLEVEL% NEQ 0 ( echo FAILED: version & popd & exit /b 1 )

echo Running cmd_help test...
..\fun.exe help
IF %ERRORLEVEL% NEQ 0 ( echo FAILED: help & popd & exit /b 1 )

echo All tests completed successfully.
popd
rmdir /s /q %TESTDIR%
endlocal
