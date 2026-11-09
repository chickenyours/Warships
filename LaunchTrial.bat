@echo off
if exist "%~dp0Dist\SourceDockTrial\Windows\Warships.exe" (
    start "Warships Source Dock Trial" "%~dp0Dist\SourceDockTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\TacticalTrial\Windows\Warships.exe" (
    start "Warships Tactical Trial" "%~dp0Dist\TacticalTrial\Windows\Warships.exe" -windowed -ResX=1920 -ResY=1080 %*
    exit /b 0
)
if exist "%~dp0Dist\FineWaterTrial\Windows\Warships.exe" (
    start "Warships Fine Water Trial" "%~dp0Dist\FineWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\DensityFoamTrial\Windows\Warships.exe" (
    start "Warships Density Foam Trial" "%~dp0Dist\DensityFoamTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\OpenStrandWaterTrial\Windows\Warships.exe" (
    start "Warships Open Strand Foam Trial" "%~dp0Dist\OpenStrandWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\ClusterWaterTrial\Windows\Warships.exe" (
    start "Warships Clustered Foam Trial" "%~dp0Dist\ClusterWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\FilamentWaterTrial\Windows\Warships.exe" (
    start "Warships Harbor Water Trial" "%~dp0Dist\FilamentWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\RippleWaterTrial\Windows\Warships.exe" (
    start "Warships Ripple Water Trial" "%~dp0Dist\RippleWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\ScreenshotWaterTrial\Windows\Warships.exe" (
    start "Warships Screenshot Water Trial" "%~dp0Dist\ScreenshotWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900 %*
    exit /b 0
)
if exist "%~dp0Dist\SourceWaterTrial\Windows\Warships.exe" (
    start "Warships Source Water Trial" "%~dp0Dist\SourceWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900
    exit /b 0
)
if exist "%~dp0Dist\ClearWaterTrial\Windows\Warships.exe" (
    start "Warships Clear Water Trial" "%~dp0Dist\ClearWaterTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900
    exit /b 0
)
if exist "%~dp0Dist\SpectralTrial\Windows\Warships.exe" (
    start "Warships Spectral Sea Trial" "%~dp0Dist\SpectralTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900
    exit /b 0
)
if exist "%~dp0Dist\SeaTrial\Windows\Warships.exe" (
    start "Warships Sea Trial" "%~dp0Dist\SeaTrial\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900
    exit /b 0
)
if exist "%~dp0Dist\Windows\Warships.exe" (
    start "Warships Sea Trial" "%~dp0Dist\Windows\Warships.exe" -windowed -ResX=1600 -ResY=900
    exit /b 0
)
set "UE_ROOT=D:\UE5\engine\UE_5.7"
start "Warships Sea Trial" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0Warships.uproject" /Game/Maps/Archipelago -game -windowed -ResX=1600 -ResY=900 -NoSplash %*
