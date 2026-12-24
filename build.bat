@echo off
setlocal
g++ -std=c++17 -Os -s -static -fno-rtti -fno-exceptions -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra ^
    src\lexer.cpp src\parser.cpp src\sema.cpp src\emit_c.cpp src\emit_cpp.cpp src\emit_asm.cpp src\main.cpp ^
    -o py2low.exe
if errorlevel 1 exit /b 1
for %%A in (py2low.exe) do echo built py2low.exe (%%~zA bytes)
