@echo off
setlocal enabledelayedexpansion
rem ---------------------------------------------------------------
rem  MATTER build - standalone particle physics lab
rem  toolchain: C:\Dev\tools\w64devkit   raylib: C:\Dev\lib\raylib
rem ---------------------------------------------------------------
set ROOT=%~dp0
set RAYLIB=C:\Dev\lib\raylib
set GCC=C:\Dev\tools\w64devkit\bin\gcc.exe
if not exist "%GCC%" set GCC=gcc

if not exist "%RAYLIB%\include\raylib.h" (
  echo [!] raylib not found at %RAYLIB%
  echo     put include\ and lib\ under %RAYLIB%
  pause
  exit /b 1
)

if not exist "%ROOT%build" mkdir "%ROOT%build"

echo building MATTER with:
"%GCC%" --version | findstr /r "."
echo.

"%GCC%" "%ROOT%src\main.c" "%ROOT%src\common.c" "%ROOT%src\matter.c" "%ROOT%src\menu.c" "%ROOT%src\sim_music.c" ^
  -o "%ROOT%build\Matter.exe" ^
  -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1 ^
  -I "%RAYLIB%\include" -L "%RAYLIB%\lib" ^
  -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -static -mwindows

if errorlevel 1 (
  echo.
  echo BUILD FAILED
  pause
  exit /b 1
)
echo.
echo   built %ROOT%build\Matter.exe
echo.
