@echo off
setlocal
pushd "%~dp0"
if not exist bin mkdir bin
if defined VSCMD_VER goto compile
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT goto failed
set "PATH=%SystemRoot%\System32;%SystemRoot%;%SystemRoot%\System32\Wbem"
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 goto failed
:compile
rc /nologo /fo bin\CapsLangSwitcher.res CapsLangSwitcher.rc
if errorlevel 1 goto failed
cl /nologo /W4 /O2 /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /Fo:bin\ /Fe:bin\CapsLangSwitcher.exe CapsLangSwitcher.cpp bin\CapsLangSwitcher.res /link /SUBSYSTEM:WINDOWS /MANIFEST:NO user32.lib gdi32.lib shell32.lib advapi32.lib ole32.lib oleaut32.lib gdiplus.lib taskschd.lib wtsapi32.lib
if errorlevel 1 goto failed
popd
exit /b 0
:failed
popd
exit /b 1
