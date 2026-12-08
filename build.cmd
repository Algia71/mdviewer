@echo off
rem ==========================================================================
rem  build.cmd - MD Viewer
rem  Builds obj\MdCore.lib (static library) and bin\MDViewer.exe (x64,
rem  static CRT, no dependencies). Run from any prompt: the Visual Studio
rem  environment is located with vswhere when it is not already set.
rem ==========================================================================

setlocal
cd /d "%~dp0"

if defined VCToolsInstallDir goto :HaveVS
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :NoVS
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not exist "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" goto :NoVS
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
:HaveVS

if not exist obj\MdCore mkdir obj\MdCore
if not exist obj\MDViewer mkdir obj\MDViewer
if not exist bin mkdir bin

if exist src\MDViewer\MDViewer.ico goto :HaveIcon
powershell -NoProfile -ExecutionPolicy Bypass -File tools\MakeIcon.ps1 src\MDViewer\MDViewer.ico || exit /b 1
:HaveIcon

set CFLAGS=/nologo /c /W4 /WX /O2 /Oi /GS /Gy /Gw /MT /DNDEBUG /utf-8 /std:c17 /Zc:wchar_t

echo Compiling MdCore...
cl %CFLAGS% /Foobj\MdCore\ src\MdCore\*.c || exit /b 1
lib /nologo /out:obj\MdCore.lib obj\MdCore\*.obj || exit /b 1

echo Compiling MDViewer...
cl %CFLAGS% /Foobj\MDViewer\ src\MDViewer\*.c || exit /b 1
rc /nologo /fo obj\MDViewer\MDViewer.res src\MDViewer\MDViewer.rc || exit /b 1

echo Linking...
link /nologo /OUT:bin\MDViewer.exe /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF ^
   /MANIFEST:NO /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA ^
   obj\MDViewer\*.obj obj\MDViewer\MDViewer.res obj\MdCore.lib ^
   user32.lib gdi32.lib shell32.lib shlwapi.lib ole32.lib comdlg32.lib ^
   windowscodecs.lib uuid.lib dwmapi.lib advapi32.lib uxtheme.lib comctl32.lib ^
   || exit /b 1

echo Built bin\MDViewer.exe
exit /b 0

:NoVS
echo Visual Studio C++ tools (x64) not found.
exit /b 1
