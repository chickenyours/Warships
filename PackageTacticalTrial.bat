@echo off
setlocal
if not defined UE_ROOT set "UE_ROOT=D:\UE5\engine\UE_5.7"
set "WARSHIPS_ARCHIVE=%~dp0Dist\TacticalTrial"
call "%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" WarshipsEditor Win64 Development -Project="%~dp0Warships.uproject" -WaitMutex -NoHotReloadFromIDE -NoUBA -NoPCH -NoSharedPCH -MaxParallelActions=1
if errorlevel 1 exit /b %errorlevel%
"%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "%~dp0Warships.uproject" -run=pythonscript -script="%~dp0Tools\refresh_tactical_water.py" -unattended -nop4 -nosplash -NullRHI
if errorlevel 1 exit /b %errorlevel%
call "%UE_ROOT%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun -project="%~dp0Warships.uproject" -noP4 -platform=Win64 -clientconfig=Development -build -skipbuildeditor -ubtargs="-NoPCH -NoSharedPCH -NoUBA -MaxParallelActions=1" -cook -map=/Game/Maps/Archipelago -stage -pak -iostore -archive -archivedirectory="%WARSHIPS_ARCHIVE%"
if errorlevel 1 exit /b %errorlevel%
copy /Y "%~dp0README.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\README.zh-CN.md" >nul
copy /Y "%~dp0NavalGameplay.json" "%WARSHIPS_ARCHIVE%\Windows\NavalGameplay.json" >nul
exit /b %errorlevel%
