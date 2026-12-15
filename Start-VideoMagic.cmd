@echo off
setlocal
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0tools\Start-VideoMagicIndexed.ps1" %*
if errorlevel 1 (
    echo.
    echo VideoMagic could not start. See the error above.
    pause
    exit /b 1
)
endlocal
