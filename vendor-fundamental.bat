@ECHO OFF
setlocal EnableExtensions DisableDelayedExpansion

set "SRC_ROOT=%~dp0..\fundamental"
set "DST_ROOT=%~dp0vendor\fundamental"
for %%I in ("%SRC_ROOT%") do set "SRC_ROOT=%%~fI"
for %%I in ("%DST_ROOT%") do set "DST_ROOT=%%~fI"

call :require_source "arch"
if errorlevel 1 exit /b 1
call :require_source "src"
if errorlevel 1 exit /b 1
call :require_source "include"
if errorlevel 1 exit /b 1
call :require_source ".opencode\skills"
if errorlevel 1 exit /b 1

call :copy_tree "arch"
if errorlevel 1 exit /b 1
call :copy_tree "src"
if errorlevel 1 exit /b 1
call :copy_tree "include"
if errorlevel 1 exit /b 1
call :copy_tree ".opencode\skills"
if errorlevel 1 exit /b 1

call :verify_tree "arch"
if errorlevel 1 exit /b 1
call :verify_tree "src"
if errorlevel 1 exit /b 1
call :verify_tree "include"
if errorlevel 1 exit /b 1
call :verify_tree ".opencode\skills"
if errorlevel 1 exit /b 1

echo Vendored fundamental into vendor\fundamental
exit /b 0

:require_source
set "TREE=%~1"
if not exist "%SRC_ROOT%\%TREE%\" goto :require_source_missing
exit /b 0

:require_source_missing
echo Error: missing source directory: "%SRC_ROOT%\%TREE%" 1>&2
exit /b 1

:copy_tree
set "TREE=%~1"
xcopy "%SRC_ROOT%\%TREE%" "%DST_ROOT%\%TREE%\" /E /I /Y /H /Q
if errorlevel 1 goto :copy_tree_failed
exit /b 0

:copy_tree_failed
echo Error: failed to copy tree: "%TREE%" 1>&2
exit /b 1

:verify_tree
set "TREE=%~1"
for /F "delims=" %%F in ('dir /B /S /A-D "%SRC_ROOT%\%TREE%\*" 2^>nul') do call :verify_file "%%F" "%TREE%" || exit /b 1
exit /b 0

:verify_file
setlocal
set "SRC_FILE=%~1"
set "TREE=%~2"
call set "REL_FILE=%%SRC_FILE:%SRC_ROOT%\%TREE%\=%%"
set "DST_FILE=%DST_ROOT%\%TREE%\%REL_FILE%"
if not exist "%DST_FILE%" goto :verify_missing_dest
fc /B "%SRC_FILE%" "%DST_FILE%" >nul
if errorlevel 2 goto :verify_compare_error
if errorlevel 1 goto :verify_content_mismatch
exit /b 0

:verify_missing_dest
echo Error: missing destination file: "%DST_FILE%" 1>&2
exit /b 1

:verify_compare_error
echo Error: failed to compare destination file: "%DST_FILE%" 1>&2
exit /b 1

:verify_content_mismatch
echo Error: content mismatch at destination file: "%DST_FILE%" 1>&2
exit /b 1
