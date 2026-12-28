@echo off
setlocal

rem -------------------------------------------------
rem Optimized Profile Vulkan batch – references original script
rem Original file: C:\Users\boyth\Documents\GitHub\TomodachiLife-recomp\Profile Vulkan.bat
rem -------------------------------------------------

rem --- Configuration ------------------------------------------------
set "SSBU_RENDERER=vk"
set "SSBU_GLSTATS=1"
set "SSBU_VK_FLASHLOG=0"
if /i "%~1"=="flash" set "SSBU_VK_FLASHLOG=1"

rem Disable profiling timers by default (save overhead)
if /i "%~1"=="profile" (
    set "SSBU_VK_GPUTIME=1"
    set "SSBU_VK_PASSTIME=1"
    set "SSBU_VK_DRAWPROF=1"
)

set "SSBU_ERROR_DIALOG=0"
set "SSBU_ROMFS=%~dp0build\dump\romfs"
set "SSBU_USERDATA=%~dp0build\userdata"
set "SSBU_OS_CONSOLE_CORES=1"
set "SSBU_KEYBOARD_PLAYER=1"
set "SSBU_SHOW=1"

rem -------------------------------------------------
rem Prepare environment and launch game
rem -------------------------------------------------
pushd "%~dp0build\work"

if not exist "%GAME_EXE%" (
    echo The prepared tomodachi_play.exe was not found. Build the game first.
    pause
    exit /b 1
)
if not exist "%GAME_ELF%" (
    echo The 1.0.4 game binary was not found. Install the game first.
    pause
    exit /b 1
)

tomodachi_play.exe "%GAME_ELF%" 0
set "run_result=%ERRORLEVEL%"

popd
endlocal & exit /b %run_result%