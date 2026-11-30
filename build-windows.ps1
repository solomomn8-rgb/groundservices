# Custom Weather Control Panel — Windows build script
# Edit $XPlaneSdkDir below to point to your X-Plane 12 SDK root
# (the folder that contains "C headers\XPLM\XPLMDefs.h")

$ErrorActionPreference = "Stop"

# ==================== CHANGE THIS PATH ====================
$XPlaneSdkDir = "C:\X-Plane SDK"
# ==========================================================

if (-not (Test-Path "$XPlaneSdkDir\C headers\XPLM\XPLMDefs.h")) {
    Write-Error "X-Plane SDK headers not found at: $XPlaneSdkDir"
    Write-Host "Please edit $PSScriptRoot\build-windows.ps1 and set `$XPlaneSdkDir to your SDK folder."
    exit 1
}

Write-Host "Using X-Plane SDK: $XPlaneSdkDir" -ForegroundColor Cyan

cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
    -DXPLANE_SDK_DIR="$XPlaneSdkDir" `
    -DCMAKE_BUILD_TYPE=Release

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build build --config Release

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Build complete: build\Release\win.xpl" -ForegroundColor Green