# Written by NFG.
<#
.SYNOPSIS
  Two-stage Profile-Guided Optimization (PGO) build helper for NFG shared engine binaries (nfg_ps2 / nfg_psx).
  Uses the portable llvm-mingw Clang + llvm-profdata + CMake + Ninja toolchain on Windows.

.PARAMETER Target
  Engine target(s) to PGO-optimize: "nfg_ps2", "nfg_psx", or "all" (default: "all").

.PARAMETER Game
  Optional game folder slug under games/ (e.g., "sh2-covenant" or "koudelka") for automated headless training.
  If omitted, checks common installed game slugs automatically.

.PARAMETER Frames
  Number of frames to execute during headless training per engine (default: 600).

.PARAMETER BuildDir
  Final PGO-optimized CMake build directory (default: "build/pgo").

.PARAMETER SkipTrain
  Reuse existing .profraw files in build/pgo-prof instead of rebuilding and running Stage 1 instrumentation.

.PARAMETER Stage
  Copy the final PGO-built engine binary (nfg_ps2.exe / nfg_psx.exe) into engine/ on success.
#>
param(
    [ValidateSet("nfg_ps2", "nfg_psx", "all")]
    [string]$Target = "all",
    [string]$Game = "",
    [int]$Frames = 600,
    [string]$BuildDir = "build/pgo",
    [switch]$SkipTrain,
    [switch]$Stage
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$RepoSlash = $RepoRoot.Replace('\', '/')
$CMake = Join-Path $RepoRoot "tools\portable\cmake\bin\cmake.exe"
$Ninja = Join-Path $RepoRoot "tools\portable\ninja\ninja.exe"
$ClangXX = Join-Path $RepoRoot "tools\portable\llvm-mingw\bin\clang++.exe"
$LlvmProfdata = Join-Path $RepoRoot "tools\portable\llvm-mingw\bin\llvm-profdata.exe"
$EnvPs1 = Join-Path $RepoRoot "tools\portable\env.ps1"

foreach ($tool in @($CMake, $Ninja, $ClangXX, $LlvmProfdata)) {
    if (-not (Test-Path $tool)) {
        Write-Error "Required portable tool missing: $tool. Run scripts/portable.ps1 first."
        exit 1
    }
}

if (Test-Path $EnvPs1) {
    . $EnvPs1
}

$Targets = if ($Target -eq "all") { @("nfg_ps2", "nfg_psx") } else { @($Target) }
$GenDir = Join-Path $RepoRoot "build\pgo-gen"
$ProfDir = Join-Path $RepoRoot "build\pgo-prof"
$MergedProf = Join-Path $ProfDir "nocturne.profdata"
$FinalDir = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $RepoRoot $BuildDir }

New-Item -ItemType Directory -Force -Path $ProfDir | Out-Null

function Invoke-ConfigureAndBuild {
    param(
        [string]$Dir,
        [string]$CxxFlags,
        [string]$ExeLinkerFlags,
        [string[]]$BuildTargets
    )
    $wgpu = "$RepoSlash/third_party/wgpu-native"
    $sdl2 = "$RepoSlash/third_party/sdl2"
    $cmArgs = @(
        "-S", $RepoRoot,
        "-B", $Dir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_MAKE_PROGRAM=$Ninja",
        "-DCMAKE_CXX_COMPILER=$($ClangXX.Replace('\', '/'))",
        "-DPS2_WGPU_DIR=$wgpu",
        "-DCMAKE_PREFIX_PATH=$sdl2",
        "-DCMAKE_CXX_FLAGS=$CxxFlags",
        "-DCMAKE_EXE_LINKER_FLAGS=$ExeLinkerFlags"
    )
    & $CMake @cmArgs
    if ($LASTEXITCODE -ne 0) {
        Write-Error "CMake configure failed for $Dir"
        exit $LASTEXITCODE
    }
    foreach ($t in $BuildTargets) {
        & $Ninja -C $Dir -j 1 $t
        if ($LASTEXITCODE -ne 0) {
            Write-Error "Ninja build failed for target $t in $Dir"
            exit $LASTEXITCODE
        }
    }
}

function Find-GameDir {
    param(
        [string]$EngineTarget,
        [string]$RequestedGame
    )
    $gamesRoot = Join-Path $RepoRoot "games"
    if (-not (Test-Path $gamesRoot)) { return $null }
    if (-not [string]::IsNullOrWhiteSpace($RequestedGame)) {
        $cand = Join-Path $gamesRoot $RequestedGame
        if (Test-Path $cand) { return $cand }
    }
    $slugs = if ($EngineTarget -eq "nfg_psx") {
        @("koudelka")
    } else {
        @("sh2-covenant", "sh1", "sh3-ftnw")
    }
    foreach ($slug in $slugs) {
        $cand = Join-Path $gamesRoot $slug
        if (Test-Path $cand) { return $cand }
    }
    return $null
}

Push-Location $RepoRoot
try {
    if (-not $SkipTrain) {
        Write-Host "==> Stage 1: Configuring and building instrumented PGO targets ($($Targets -join ', '))" -ForegroundColor Cyan
        Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $ProfDir "*.profraw")
        Invoke-ConfigureAndBuild -Dir $GenDir -CxxFlags "-fprofile-instr-generate" -ExeLinkerFlags "-fprofile-instr-generate" -BuildTargets $Targets

        Write-Host "==> Stage 2: Collecting runtime PGO profiles ($Frames frames headless)" -ForegroundColor Cyan
        $env:LLVM_PROFILE_FILE = (Join-Path $ProfDir "nocturne_%p_%m.profraw")
        foreach ($t in $Targets) {
            $exe = Join-Path $GenDir "$t.exe"
            $gdir = Find-GameDir -EngineTarget $t -RequestedGame $Game
            if (-not $gdir) {
                Write-Warning "No installed game folder found under games/ for $t. Run a manual session of $exe with LLVM_PROFILE_FILE set, then rerun with -SkipTrain."
                continue
            }
            Write-Host "    Training $t against $gdir ($Frames frames)..." -ForegroundColor Yellow
            if ($t -eq "nfg_psx") {
                & $exe --game-dir $gdir --headless --frames $Frames
            } else {
                & $exe --game-dir $gdir --headless --frames $Frames
            }
            if ($LASTEXITCODE -ne 0) {
                Write-Warning "$t training run exited with code $LASTEXITCODE"
            }
        }
        Remove-Item Env:\LLVM_PROFILE_FILE -ErrorAction SilentlyContinue
    }

    $rawFiles = Get-ChildItem -Path $ProfDir -Filter "*.profraw" -ErrorAction SilentlyContinue
    if (-not $rawFiles -or $rawFiles.Count -eq 0) {
        Write-Error "No .profraw files found in $ProfDir. Install at least one game under games/ or run an instrumented build manually before merging."
        exit 1
    }

    Write-Host "==> Stage 3: Merging $($rawFiles.Count) raw profile(s) -> $MergedProf" -ForegroundColor Cyan
    $rawPaths = $rawFiles | ForEach-Object { $_.FullName }
    & $LlvmProfdata merge -output=$MergedProf @rawPaths
    if ($LASTEXITCODE -ne 0) {
        Write-Error "llvm-profdata merge failed ($LASTEXITCODE)"
        exit $LASTEXITCODE
    }

    Write-Host "==> Stage 4: Building final PGO-optimized binaries in $FinalDir" -ForegroundColor Cyan
    $profSlash = $MergedProf.Replace('\', '/')
    $useFlags = "-fprofile-instr-use=$profSlash -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled"
    Invoke-ConfigureAndBuild -Dir $FinalDir -CxxFlags $useFlags -ExeLinkerFlags "" -BuildTargets $Targets

    if ($Stage) {
        $engineDir = Join-Path $RepoRoot "engine"
        New-Item -ItemType Directory -Force -Path $engineDir | Out-Null
        foreach ($t in $Targets) {
            $srcExe = Join-Path $FinalDir "$t.exe"
            if (Test-Path $srcExe) {
                Copy-Item -Force $srcExe (Join-Path $engineDir "$t.exe")
                Write-Host "    Staged engine/$t.exe" -ForegroundColor Green
            }
        }
    }

    Write-Host "[PASS] PGO build complete in $FinalDir" -ForegroundColor Green
} finally {
    Pop-Location
}
