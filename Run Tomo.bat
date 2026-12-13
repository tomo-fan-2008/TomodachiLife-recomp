@echo off
setlocal

rem ============================================================
rem  Run Tomo.bat - just play, on Vulkan, as fast as it goes.
rem  All of the game's text output goes to a single log file
rem  (build\logs\last_run.log, overwritten each run) instead of
rem  the console, and every profiler / diagnostic logger is
rem  explicitly off, so it stays off even if one of these
rem  variables happens to be set in your Windows environment.
rem  For profiling runs use "Profile Vulkan.bat" instead.
rem ============================================================

set "SSBU_RENDERER=vk"

rem --- performance options on (these are the code defaults;
rem     set explicitly so an inherited =0 cannot slow you down)
set "SSBU_VK_DEFER_MUT=1"
set "SSBU_VK_LIVEIDX=1"
set "SSBU_VK_BXSKIP=1"

rem --- every profiler + needless logger off
set "SSBU_VK_DRAWPROF=0"
set "SSBU_VK_GPUTIME=0"
set "SSBU_VK_PASSTIME=0"
set "SSBU_VK_FLASHLOG=0"
set "SSBU_VK_STALLLOG=0"
set "SSBU_VK_HOLDLOG=0"
set "SSBU_VK_CSCAN_LOG=0"
set "SSBU_VK_IMGLOG="
rem (IMGLOG, GLSTATS and PREPPROF below are unset, not set to 0: their
rem  checks are presence-based in older builds, so =0 would switch them ON)
set "SSBU_VK_RTLOG=0"
set "SSBU_VK_UILOG=0"
set "SSBU_GLSTATS="
set "TOMO_PREPPROF="
set "SSBU_VK_NODRAW="

rem --- the usual player setup (same as "Profile Vulkan.bat")
set "SSBU_ERROR_DIALOG=0"
set "SSBU_ROMFS=%~dp0build\dump\romfs"
set "SSBU_USERDATA=%~dp0build\userdata"
set "SSBU_OS_CONSOLE_CORES=1"
set "SSBU_KEYBOARD_PLAYER=1"
set "SSBU_SHOW=1"
if exist "%~dp0build\sysdata\fonts" set "SSBU_FONTS=%~dp0build\sysdata\fonts"

rem The installer prepares shaders for tomodachi_play.exe specifically.
set "GAME_EXE=%~dp0build\work\tomodachi_play.exe"
set "GAME_ELF=%~dp0build\binaries\1.0.4\main.elf"
set "LOG_FILE=%~dp0build\logs\last_run.log"

rem Keep tomodachi_play.exe current with the latest build, if one was made.
if exist "%~dp0build\work\tomodachi_native.exe" copy /Y "%~dp0build\work\tomodachi_native.exe" "%GAME_EXE%" >nul 2>&1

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

if not exist "%~dp0build\logs" mkdir "%~dp0build\logs"

pushd "%~dp0build\work"
tomodachi_play.exe "%GAME_ELF%" 0 > "%LOG_FILE%" 2>&1
set "run_result=%ERRORLEVEL%"
popd

if not "%run_result%"=="0" (
    echo The game exited with code %run_result%.
    echo Its log is in: build\logs\last_run.log
    pause
)
endlocal & exit /b %run_result%
