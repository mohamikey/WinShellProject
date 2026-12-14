@echo off
setlocal
cd /d "%~dp0.."
if not exist winshell.exe (
  echo ERROR: winshell.exe not found. Build the project first; see README.md.
  exit /b 1
)
set FAIL=0
echo [1/9] Help command
winshell.exe -c help
if errorlevel 1 set FAIL=1
echo [2/9] Environment expansion
winshell.exe -c "echo %%WINDIR%%"
echo [3/9] Output redirection
winshell.exe -c "echo WinShellTest > test_output.txt"
if not exist test_output.txt (echo FAIL: redirection did not create file.& set FAIL=1)
echo [4/9] Append redirection
winshell.exe -c "echo SecondLine >> test_output.txt"
echo [5/9] External pipeline
winshell.exe -c "cmd /c echo pipeline_test ^| findstr pipeline_test"
echo [6/9] CMD built-in fallback
winshell.exe -c dir >nul
if errorlevel 1 set FAIL=1
echo [7/9] Command chaining
winshell.exe -c "echo chain_first; echo chain_second"
echo [8/9] Command substitution
winshell.exe -c "echo user=$(whoami)"
echo [9/9] Shell script
winshell.exe -c "source examples/demo.wsh"
echo.
if "%FAIL%"=="1" (echo One or more checks returned an error.& exit /b 1)
echo Test commands completed. Inspect output and test_output.txt; GUI persistence must be checked manually.
endlocal
