@echo off
setlocal

set "SSBU_RENDERER=gl"
set "SSBU_GLSTATS=1"
set "TOMO_PREPPROF=1"
set "TOMO_CBUF_CACHE_STATS=1"

if not exist "%~dp0build\work\TomodachiLauncher.exe" (
    echo TomodachiLauncher.exe was not found. Build the game first.
    pause
    exit /b 1
)

pushd "%~dp0build\work"
TomodachiLauncher.exe
set "run_result=%ERRORLEVEL%"
popd
endlocal & exit /b %run_result%
