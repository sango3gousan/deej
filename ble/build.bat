@echo off
setlocal
if not defined VSCMD_VER (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%i\Common7\Tools\VsDevCmd.bat" -arch=amd64
)
cl /nologo /EHsc /std:c++20 /O2 /MT /Fo"%TEMP%\deej-ble.obj" /Fe"%~dp0..\deej-ble.exe" "%~dp0receiver.cpp" windowsapp.lib
if errorlevel 1 exit /b 1
if /i not "%~1"=="test" exit /b 0
cl /nologo /EHsc /std:c++20 /Fo"%TEMP%\deej-test.obj" /Fe"%TEMP%\deej-test.exe" "%~dp0test.cpp"
if errorlevel 1 exit /b 1
"%TEMP%\deej-test.exe"
exit /b %errorlevel%
