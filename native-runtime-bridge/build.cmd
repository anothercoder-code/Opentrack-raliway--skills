@echo off
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -products * -latest -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" exit /b 2
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 exit /b 2
set "VSLANG=1033"
if defined OT_RB_SDK (set "RBSDK=%OT_RB_SDK%") else (set "RBSDK=D:\opentrack\OTUndo\out\build-sdk\Windows Kits\10")
if exist "%RBSDK%\Lib\10.0.26100.0\um\x86\kernel32.lib" (
 set "INCLUDE=%RBSDK%\Include\10.0.26100.0\ucrt;%RBSDK%\Include\10.0.26100.0\shared;%RBSDK%\Include\10.0.26100.0\um;%INCLUDE%"
 set "LIB=%RBSDK%\Lib\10.0.26100.0\ucrt\x86;%RBSDK%\Lib\10.0.26100.0\um\x86;%LIB%"
)
if not exist out mkdir out
set "FLAGS=/nologo /O2 /MT /W4 /WX /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_WIN32_WINNT=0x0601 /Isrc"
cl %FLAGS% /LD src\bridge.c src\bridge_policy.c src\fingerprint.c src\ot_exception.c src\json_lite.c /Fo:out\ /Fe:out\ot-runtime-bridge.dll /link /DEF:bridge.def /MACHINE:X86 /INCREMENTAL:NO /MANIFEST:NO user32.lib advapi32.lib
if errorlevel 1 exit /b 1
cl %FLAGS% src\launcher.c src\fingerprint.c /Fo:out\ /Fe:out\ot-runtime-bridge.exe /link /MACHINE:X86 /SUBSYSTEM:CONSOLE /INCREMENTAL:NO /MANIFEST:NO user32.lib advapi32.lib
if errorlevel 1 exit /b 1
cl %FLAGS% tests\policy_tests.c src\bridge_policy.c src\json_lite.c /Fo:out\ /Fe:out\bridge-policy-tests.exe /link /MACHINE:X86 /SUBSYSTEM:CONSOLE /INCREMENTAL:NO /MANIFEST:NO
if errorlevel 1 exit /b 1
cl %FLAGS% /DRB_TEST_HARNESS tests\adapter_tests.c src\bridge_policy.c src\fingerprint.c src\ot_exception.c src\json_lite.c /Fo:out\ /Fe:out\bridge-adapter-tests.exe /link /MACHINE:X86 /SUBSYSTEM:CONSOLE /INCREMENTAL:NO /MANIFEST:NO user32.lib advapi32.lib
if errorlevel 1 exit /b 1
echo Build complete. No OpenTrack process was started.
exit /b 0
