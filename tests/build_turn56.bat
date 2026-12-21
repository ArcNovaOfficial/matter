@echo off
rem Build the MATTER turn-56 software-cursor / resolution audit probe (console).
rem Run from the MATTER root: tests\build_turn56.bat
setlocal
set GCC=C:\Dev\tools\w64devkit\bin\gcc.exe
if not exist "%GCC%" set GCC=gcc
"%GCC%" tests\turn56_audit.c -o tests\turn56_audit.exe ^
  -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1 ^
  -I src -I C:\Dev\lib\raylib\include ^
  -L C:\Dev\lib\raylib\lib -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -static
if errorlevel 1 exit /b 1
echo built tests\turn56_audit.exe
