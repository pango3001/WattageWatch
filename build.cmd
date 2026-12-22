@echo off
setlocal
cd /d "%~dp0"

set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo vcvars64.bat not found at "%VCVARS%" - adjust VCVARS in build.cmd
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
