@echo off
setlocal
cd /d "%~dp0"
for %%I in (zig.exe) do set "ZIGDIR=%%~dp$PATH:I"
if not defined ZIGDIR exit /b 1
zig rc PinFour.rc PinFour.res || exit /b 1
zig cc PinFour.c PinFour.res -o PinFour.exe -Os -s -nostdlib -isystem "%ZIGDIR%lib\libc\include\any-windows-any" -lkernel32 -Wl,--subsystem,windows -luser32 -lgdi32 -ladvapi32 -lversion -Wall
exit /b %errorlevel%

