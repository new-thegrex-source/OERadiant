@echo off
setlocal
set "sourceDir=%~dp0."
set "buildDir=%~dp0build-vs2022"
set "cmakeExe=cmake.exe"
where %cmakeExe% >nul 2>nul
if not errorlevel 1 goto configure

set "cmakeExe="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%vswhere%" for /f "usebackq delims=" %%F in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.CMake.Project -find Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`) do set "cmakeExe=%%F"
if defined cmakeExe goto configure

echo CMake is required. Install Visual Studio 2022 with Desktop development with C++ and C++ CMake tools for Windows. 1>&2
exit /b 1

:configure
"%cmakeExe%" -S "%sourceDir%" -B "%buildDir%" -G "Visual Studio 17 2022" -A x64
if errorlevel 1 exit /b 1
"%cmakeExe%" --build "%buildDir%" --config Release --target OERadiant --parallel
if errorlevel 1 exit /b 1
echo Built "%buildDir%\Release\OERadiant.exe"
