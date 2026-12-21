@echo off
rem Build the MATTER final mechanics probe (console subsystem, project flags).
rem Run from the MATTER root: tests\build_probe.bat
setlocal
set GCC=C:\Dev\tools\w64devkit\bin\gcc.exe
if not exist "%GCC%" set GCC=gcc
"%GCC%" tests\final_probe.c -o tests\final_probe.exe ^
  -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1 ^
  -I src -I C:\Dev\lib\raylib\include ^
  -L C:\Dev\lib\raylib\lib -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -static
if errorlevel 1 exit /b 1
echo built tests\final_probe.exe
echo run: tests\final_probe.exe  ^(all sections^)  ^|  --soak 50000 fast  ^|  --hash
