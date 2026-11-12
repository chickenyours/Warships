@echo off
if not defined UE_ROOT set "UE_ROOT=D:\UE5\engine\UE_5.7"
set "WARSHIPS_ARCHIVE=%~dp0Dist\SourceDockTrial"
set "WARSHIPS_DDC=%~dp0Saved\LocalDDC"
if not exist "%WARSHIPS_DDC%" mkdir "%WARSHIPS_DDC%"
call "%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" WarshipsEditor Win64 Development -Project="%~dp0Warships.uproject" -WaitMutex -NoHotReloadFromIDE -NoUBA -NoPCH -NoSharedPCH -MaxParallelActions=1
if errorlevel 1 exit /b %errorlevel%
"%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "%~dp0Warships.uproject" -run=pythonscript -script="%~dp0Tools\prepare_detail_water.py" -unattended -nop4 -nosplash -NullRHI -DDC=NoZenLocalFallback -LocalDataCachePath="%WARSHIPS_DDC%"
if errorlevel 1 exit /b %errorlevel%
call "%UE_ROOT%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun -project="%~dp0Warships.uproject" -noP4 -platform=Win64 -clientconfig=Development -build -skipbuildeditor -ubtargs="-NoPCH -NoSharedPCH -NoUBA -MaxParallelActions=1" -cook -AdditionalCookerOptions="-DDC=NoZenLocalFallback -LocalDataCachePath=%WARSHIPS_DDC%" -map=/Game/Maps/Archipelago -stage -pak -iostore -prereqs -nodebuginfo -archive -archivedirectory="%WARSHIPS_ARCHIVE%"
if errorlevel 1 exit /b %errorlevel%
copy /Y "%~dp0README.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\README.zh-CN.md" >nul
if errorlevel 1 exit /b 1
copy /Y "%~dp0NavalGameplay.json" "%WARSHIPS_ARCHIVE%\Windows\NavalGameplay.json" >nul
if errorlevel 1 exit /b 1
if not exist "%WARSHIPS_ARCHIVE%\Windows\Docs" mkdir "%WARSHIPS_ARCHIVE%\Windows\Docs"
if not exist "%WARSHIPS_ARCHIVE%\Windows\Docs" exit /b 1
call :CopyOptional "%~dp0ThirdPartyNotices\DroidSansFallback.txt" "%WARSHIPS_ARCHIVE%\Windows\Docs\DroidSansFallback.txt"
if errorlevel 1 exit /b 1
rem Historical research reports are optional in a source-only checkout.
call :CopyOptional "%~dp0Research\FFT_PORT.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\Docs\FFT_PORT.zh-CN.md"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\handling\FEEL_REFINEMENT.md" "%WARSHIPS_ARCHIVE%\Windows\Docs\FEEL_REFINEMENT.md"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\ocean_v4\PORT.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\Docs\SOURCE_WATER.zh-CN.md"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\filament_water\PORT.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\Docs\FILAMENT_WATER.zh-CN.md"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\filament_water\CLUSTERS.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\Docs\CLUSTERS.zh-CN.md"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\filament_water\STRANDS.zh-CN.md" "%WARSHIPS_ARCHIVE%\Windows\Docs\STRANDS.zh-CN.md"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\FoamInvestigation_20261105\DENSITY_FOAM.zh-CN.txt" "%WARSHIPS_ARCHIVE%\Windows\Docs\DENSITY_FOAM.zh-CN.txt"
if errorlevel 1 exit /b 1
call :CopyOptional "%~dp0Research\FineWater_20261105\FINE_WATER.zh-CN.txt" "%WARSHIPS_ARCHIVE%\Windows\Docs\FINE_WATER.zh-CN.txt"
if errorlevel 1 exit /b 1
exit /b 0

:CopyOptional
if not exist "%~1" exit /b 0
copy /Y "%~1" "%~2" >nul
exit /b %errorlevel%
