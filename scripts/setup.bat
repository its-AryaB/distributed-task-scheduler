@echo off
setlocal
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

if not defined VCPKG_ROOT (
  echo ERROR: VCPKG_ROOT is not set.
  echo Install vcpkg and set VCPKG_ROOT to its folder, then run this script again.
  exit /b 1
)
if not exist "%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" (
  echo ERROR: Could not find the vcpkg CMake toolchain under VCPKG_ROOT.
  exit /b 1
)

cmake -S "%ROOT%" -B "%ROOT%\build" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
  -DVCPKG_TARGET_TRIPLET=x64-windows ^
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON
if errorlevel 1 exit /b 1

cmake --build "%ROOT%\build" --config Release --parallel
if errorlevel 1 exit /b 1

echo Build complete.
endlocal
