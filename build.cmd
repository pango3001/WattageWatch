@echo off
setlocal
cd /d "%~dp0"

set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
)
if defined VSINSTALL if exist "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS (
    echo Could not find Visual Studio with the C++ toolset - install "Desktop development with C++".
    exit /b 1
)
call "%VCVARS%" >nul
if not exist build mkdir build

echo [1/3] Building WattageWatch.exe
cl /nologo /std:c++17 /O2 /MT /W3 /EHsc /utf-8 /DUNICODE /D_UNICODE ^
   /Fo:build\ /Fe:build\WattageWatch.exe ^
   src\main.cpp src\battery.cpp src\render.cpp ^
   /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /MANIFEST:EMBED /MANIFESTINPUT:src\app.manifest ^
   user32.lib gdi32.lib gdiplus.lib shell32.lib setupapi.lib comctl32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo [2/3] Building tests.exe
cl /nologo /std:c++17 /O2 /MT /W3 /EHsc /utf-8 /DUNICODE /D_UNICODE /I src ^
   /Fo:build\ /Fe:build\tests.exe ^
   tests\tests.cpp src\battery.cpp ^
   /link /SUBSYSTEM:CONSOLE setupapi.lib
if errorlevel 1 exit /b 1

echo [3/3] Running unit tests
build\tests.exe
if errorlevel 1 exit /b 1

echo Built build\WattageWatch.exe
