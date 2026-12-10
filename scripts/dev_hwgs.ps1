# Written by NFG.
<#
.SYNOPSIS
  Fast inner-loop dev builder and NFG-HWGS test runner (build/dev with PS2_THIN_LTO=OFF).
#>
param(
    [switch]$SkipBuild,
    [switch]$ABDiff,
    [string]$Games = "sh1,sh2-covenant,sh3-ftnw",
    [int]$Scale = 1,
    [int]$Frames = 25,
    [int]$FrameAt = 20,
    [switch]$KeepFrames
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$EnvPs1 = Join-Path $RepoRoot "tools\portable\env.ps1"
$Cmake = Join-Path $RepoRoot "tools\portable\cmake\bin\cmake.exe"
$Ninja = Join-Path $RepoRoot "tools\portable\ninja\ninja.exe"
$ClangXX = Join-Path $RepoRoot "tools\portable\llvm-mingw\bin\clang++.exe"
$Py = Join-Path $RepoRoot "tools\portable\python\python.exe"
$DevBuild = Join-Path $RepoRoot "build\dev"

if (Test-Path $EnvPs1) {
    . $EnvPs1
}

Push-Location $RepoRoot
try {
    if (-not (Test-Path (Join-Path $DevBuild "build.ninja"))) {
        Write-Host "==> Configuring fast dev build (build/dev, PS2_THIN_LTO=OFF)" -ForegroundColor Cyan
        & $Cmake -S $RepoRoot -B $DevBuild -G Ninja `
            -DCMAKE_BUILD_TYPE=Release `
            -DPS2_THIN_LTO=OFF `
            -DCMAKE_MAKE_PROGRAM="$Ninja" `
            -DCMAKE_CXX_COMPILER="$ClangXX" `
            -DPS2_WGPU_DIR="$RepoRoot/third_party/wgpu-native" `
            -DCMAKE_PREFIX_PATH="$RepoRoot/third_party/sdl2"
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    if (-not $SkipBuild) {
        Write-Host "==> Building nfg_hwgs_test and nfg_ps2 in build/dev" -ForegroundColor Cyan
        & $Ninja -C $DevBuild -j 2 nfg_hwgs_test nfg_ps2
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    Write-Host "==> Running nfg_hwgs_test" -ForegroundColor Cyan
    & (Join-Path $DevBuild "nfg_hwgs_test.exe")
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    if ($ABDiff) {
        Write-Host "==> Running A/B frame diff across $Games (scale=${Scale}x)" -ForegroundColor Cyan
        $pyArgs = @(
            "scripts/hwgs_ab_diff.py",
            "--exe", (Join-Path $DevBuild "nfg_ps2.exe"),
            "--games", $Games,
            "--scale", "$Scale",
            "--frames", "$Frames",
            "--frame-at", "$FrameAt"
        )
        if ($KeepFrames) {
            $pyArgs += "--keep-frames"
        }
        & $Py @pyArgs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
} finally {
    Pop-Location
}
