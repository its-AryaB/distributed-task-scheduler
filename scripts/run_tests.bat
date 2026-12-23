@echo off
setlocal
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
if not exist "%ROOT%\build\CTestTestfile.cmake" (
  echo Build directory not found. Run scripts\setup.bat first.
  exit /b 1
)
cmake --build "%ROOT%\build" --config Release --parallel
if errorlevel 1 exit /b 1
ctest --test-dir "%ROOT%\build" -C Release --output-on-failure
endlocal
