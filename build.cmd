@echo off
rem Builds phone-media-bridge.asi and PhoneMediaBridgeHost.exe (MSVC x64) into mod\plugins\.
setlocal
if defined VSCMD_VER goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 3
:build
set "ROOT=%~dp0"
if not exist "%ROOT%obj" mkdir "%ROOT%obj"
if not exist "%ROOT%mod\plugins\PhoneMediaBridge" mkdir "%ROOT%mod\plugins\PhoneMediaBridge"
cl /nologo /std:c++17 /EHsc /O2 /W4 /MT /LD /Fo"%ROOT%obj\\" "%ROOT%src\bridge.cpp" /Fe"%ROOT%mod\plugins\phone-media-bridge.asi" /link /NOLOGO /IMPLIB:"%ROOT%obj\bridge.lib" || exit /b 3
cl /nologo /std:c++17 /EHsc /O2 /W4 /MT /Fo"%ROOT%obj\\" "%ROOT%src\host.cpp" /Fe"%ROOT%mod\plugins\PhoneMediaBridge\PhoneMediaBridgeHost.exe" /link /NOLOGO /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib || exit /b 3
echo built: %ROOT%mod\plugins\phone-media-bridge.asi
