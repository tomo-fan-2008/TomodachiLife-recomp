@echo off
setlocal

set "SSBU_RENDERER=gl"
set "SSBU_GLSTATS=1"
rem Detailed draw timing calls QueryPerformanceCounter eight times per draw.
rem Opt in only when collecting a profile: Profile OpenGL.bat profile
if /i "%~1"=="profile" set "TOMO_PREPPROF=1"
set "SSBU_ERROR_DIALOG=0"
set "SSBU_ROMFS=%~dp0build\dump\romfs"
set "SSBU_USERDATA=%~dp0build\userdata"
set "SSBU_OS_CONSOLE_CORES=1"
set "SSBU_KEYBOARD_PLAYER=1"
set "SSBU_SHOW=1"

rem The installer warms and prepares shaders for tomodachi_play.exe specifically.
set "GAME_EXE=%~dp0build\work\tomodachi_play.exe"
set "GAME_ELF=%~dp0build\binaries\1.0.4\main.elf"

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
if exist "%~dp0build\sysdata\fonts" set "SSBU_FONTS=%~dp0build\sysdata\fonts"

pushd "%~dp0build\work"
tomodachi_play.exe "%GAME_ELF%" 0
set "run_result=%ERRORLEVEL%"
popd
endlocal & exit /b %run_result%
