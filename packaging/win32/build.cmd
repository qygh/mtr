@echo off
setlocal
if "%~2"=="" (
    echo Usage: %~nx0 VERSION OUTPUT_DIR 1>&2
    echo Run from an x64 Native Tools Command Prompt for Visual Studio. 1>&2
    exit /b 2
)
set "version=%~1"
set "out=%~f2"
if not exist "%out%\." (
    mkdir "%out%" || exit /b 1
)
pushd "%out%" || exit /b 1
cl /nologo /std:c11 /W4 /O2 /MT /D "MTR_WIN32_VERSION=\"%version%\"" ^
    "%~dp0..\..\packet\packet_win32.c" "%~dp0..\..\packet\cmdparse.c" ^
    /link /out:mtr-packet-win32.exe iphlpapi.lib ws2_32.lib
set "result=%errorlevel%"
popd
exit /b %result%
