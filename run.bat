
@echo off
setlocal

REM Optional recording name (defaults to timestamp)
if "%~1"=="" (
    for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd_HHmm"') do set "Name=%%i"
) else (
    set "Name=%~1"
)

REM Repository root (parent of scripts)
set "REPO=%~dp0.."
for %%I in ("%REPO%") do set "REPO=%%~fI"

set "WORK=%REPO%\build\work"
set "DUMP=%REPO%\build\dump"
set "INI=%REPO%\build\config\launcher.ini"

REM Read game path from launcher.ini if configured
if exist "%INI%" (
    for /f "usebackq tokens=1,* delims==" %%A in ("%INI%") do (
        if /i "%%A"=="game " set "DUMP=%%B"
        if /i "%%A"=="game" set "DUMP=%%B"
    )
)

REM Environment variables
set "SSBU_ROMFS=%DUMP%\romfs"
set "SSBU_ERROR_DIALOG=0"
set "SSBU_OS_CONSOLE_CORES=1"
set "SSBU_KEYBOARD_PLAYER=1"
set "SSBU_REC=%WORK%\play_%Name%.rec"
set "SSBU_SHOW=1"

REM Copy executable so the build can relink while the game runs
copy /Y "%WORK%\tomodachi_native.exe" "%WORK%\tomodachi_play.exe" >nul
if errorlevel 1 (
    echo ERROR: Failed to copy executable.
    exit /b 1
)

REM Start game without opening an additional console window
start "" /B /D "%WORK%" "%WORK%\tomodachi_play.exe" "%DUMP%\exefs\main.elf" > "%WORK%\play_%Name%.log" 2> "%WORK%\play_%Name%.err"

if errorlevel 1 (
    echo ERROR: Failed to start game.
    exit /b 1
)

echo Started game: recording to play_%Name%.rec
echo Log: play_%Name%.log
echo Error log: play_%Name%.err

endlocal
