@echo off
setlocal EnableExtensions
title Build Tomodachi Life

rem Build Tomodachi Life from the local NSP files and console keys.
set "REPO=%~dp0"
set "KEYS_ROOT=F:\Switch Roms"
set "BASE_PACKAGE=F:\Switch Roms\Actual Games\Tomodachi Life Living the Dream (DEMO) [NSP]\Tomodachi Life Living the Dream.nsp"
set "UPDATE_PACKAGE=F:\Switch Roms\Actual Games\Tomodachi Life Living the Dream (DEMO) [NSP]\updates\Tomodachi Life Living the Dream [010051F0207B2800][v262144][1.0.4][UPD]\Tomodachi Life Living the Dream [010051F0207B2800][v262144][1.0.4][UPD].nsp"
set "BUILD_DIR=%REPO%build"
set "VSDEVCMD=E:\Visual Studio\IDE\Common7\Tools\VsDevCmd.bat"

if not exist "%BASE_PACKAGE%" goto missing_base
if not exist "%UPDATE_PACKAGE%" goto missing_update

set "KEYS_FILE="
for /r "%KEYS_ROOT%" %%F in (prod.keys) do if not defined KEYS_FILE set "KEYS_FILE=%%~fF"
if not defined KEYS_FILE if exist "%USERPROFILE%\.switch\prod.keys" set "KEYS_FILE=%USERPROFILE%\.switch\prod.keys"
if not defined KEYS_FILE goto missing_keys

if not exist "%VSDEVCMD%" goto missing_vsdevcmd
echo Initializing Visual Studio C++ tools...
call "%VSDEVCMD%" -arch=amd64 -host_arch=amd64
if errorlevel 1 goto vsdevcmd_failed

set "PYTHON=%REPO%deps\python\python.exe"
if not exist "%PYTHON%" set "PYTHON=C:\Games\TomodachiLife\deps\python\python.exe"
if not exist "%PYTHON%" set "PYTHON=python"

rem Remove stale installer state before rebuilding.
echo Cleaning old build state...
del /f /q "%BUILD_DIR%\install_state.json" 2>nul
del /f /q "%BUILD_DIR%\state.json" 2>nul

echo Building Tomodachi Life (1.0.4)...
echo Keys: %KEYS_FILE%
echo Build folder: %BUILD_DIR%
echo.
"%PYTHON%" "%REPO%scripts\install.py" --no-gui --no-shortcuts ^
    --base "%BASE_PACKAGE%" ^
    --update "%UPDATE_PACKAGE%" ^
    --keys "%KEYS_FILE%" ^
    --build-dir "%BUILD_DIR%"
if errorlevel 1 (
    echo.
    echo Build failed. See %BUILD_DIR%\logs for details.
    pause
    exit /b 1
)

echo.
echo Build completed successfully.
echo Output: %BUILD_DIR%\work\tomodachi_native.exe
pause
endlocal
exit /b 0

:missing_base
echo ERROR: Base game package was not found:
echo        %BASE_PACKAGE%
pause
exit /b 1

:missing_update
echo ERROR: 1.0.4 update package was not found:
echo        %UPDATE_PACKAGE%
pause
exit /b 1

:missing_keys
echo ERROR: prod.keys was not found under:
echo        %KEYS_ROOT%
echo        or %USERPROFILE%\.switch
pause
exit /b 1

:missing_vsdevcmd
echo ERROR: Visual Studio's developer command file was not found:
echo        %VSDEVCMD%
echo Check that the Visual Studio C++ tools and Windows SDK are installed.
pause
exit /b 1

:vsdevcmd_failed
echo ERROR: Visual Studio could not initialize its C++ tools.
echo Check the Visual Studio C++ tools and Windows SDK installation.
pause
exit /b 1