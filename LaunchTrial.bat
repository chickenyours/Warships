@echo off
setlocal
if not defined WARSHIPS_GAMEPLAY_CONFIG set "WARSHIPS_GAMEPLAY_CONFIG=%~dp0NavalGameplay.json"
set "WARSHIPS_TRIAL=%~dp0Dist\SourceDockTrial\Windows"
for %%F in (
    "Warships.exe"
    "Warships\Binaries\Win64\Warships.exe"
    "Warships\Content\Paks\global.ucas"
    "Warships\Content\Paks\global.utoc"
    "Warships\Content\Paks\Warships-Windows.pak"
    "Warships\Content\Paks\Warships-Windows.ucas"
    "Warships\Content\Paks\Warships-Windows.utoc"
) do (
    if not exist "%WARSHIPS_TRIAL%\%%~F" (
        echo Missing SourceDockTrial file: "%WARSHIPS_TRIAL%\%%~F" 1>&2
        echo Run PackageSourceDockTrial.bat to rebuild the trial.
        pause
        exit /b 1
    )
)
echo Launching "%WARSHIPS_TRIAL%\Warships.exe"
start "Warships Source Dock Trial" /D "%WARSHIPS_TRIAL%" "%WARSHIPS_TRIAL%\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
exit /b %errorlevel%
