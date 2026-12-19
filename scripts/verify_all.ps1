# Written by NFG.
<#
.SYNOPSIS
  One-command pre-commit verification gate for Shadow Hearts: Nocturne.
  Mirrors .github/workflows/ci.yml (CI parity, 10-language i18n, C++ CTest, and all Python regression suites).

.PARAMETER BuildDir
  CMake/Ninja build directory containing compiled test executables (auto-detects build/engine, build/ci, or build/audit).

.PARAMETER IncludeStress
  Also run multi-minute GS stress benchmarks (ps2queuestresstest, ps2tilelisttest). Use when editing runtime/src/gs/.
#>
param(
    [string]$BuildDir = "",
    [switch]$IncludeStress
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$RepoSlash = $RepoRoot.Replace('\', '/')
$Py = Join-Path $RepoRoot "tools\portable\python\python.exe"
$CTest = Join-Path $RepoRoot "tools\portable\cmake\bin\ctest.exe"
$EnvPs1 = Join-Path $RepoRoot "tools\portable\env.ps1"

if (-not (Test-Path $Py)) {
    Write-Error "Portable Python not found at $Py. Run scripts/portable.ps1 first."
    exit 1
}

if (Test-Path $EnvPs1) {
    . $EnvPs1
}

if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    foreach ($candidate in @("build\engine", "build\ci", "build\audit")) {
        $full = Join-Path $RepoRoot $candidate
        if (Test-Path (Join-Path $full "CTestTestfile.cmake")) {
            $BuildDir = $full
            break
        }
    }
} elseif (-not [System.IO.Path]::IsPathRooted($BuildDir)) {
    $BuildDir = Join-Path $RepoRoot $BuildDir
}

if ([string]::IsNullOrWhiteSpace($BuildDir) -or -not (Test-Path (Join-Path $BuildDir "CTestTestfile.cmake"))) {
    Write-Error "No configured CTest build directory found (checked build/engine, build/ci, build/audit). Build targets first or pass -BuildDir."
    exit 1
}

function Invoke-Step {
    param(
        [string]$Label,
        [scriptblock]$Action
    )
    Write-Host "==> $Label" -ForegroundColor Cyan
    & $Action
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $Label (exit code $LASTEXITCODE)" -ForegroundColor Red
        exit $LASTEXITCODE
    }
}

Push-Location $RepoRoot
try {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()

    # 1. CI target parity & 10-language localization parity
    Invoke-Step "CI target parity (scripts/check_ci_parity.py)" {
        & $Py "scripts/check_ci_parity.py"
    }
    Invoke-Step "10-language localization parity (scripts/check_lang.py --strict)" {
        & $Py "scripts/check_lang.py" --strict
    }

    # 2. C++ CTest suite
    if ($IncludeStress) {
        Invoke-Step "C++ CTest suite (ALL including GS stress) in $BuildDir" {
            & $CTest --test-dir $BuildDir --output-on-failure
        }
    } else {
        Invoke-Step "C++ CTest suite (CI parity) in $BuildDir" {
            & $CTest --test-dir $BuildDir -E "ps2queuestresstest|ps2tilelisttest" --output-on-failure
        }
    }

    # 3. Recompiler, VU, and CHD Python suites
    $eeRecomp = Join-Path $BuildDir "eerecomp.exe"
    if (-not (Test-Path $eeRecomp)) {
        Write-Error "Missing $eeRecomp — build eerecomp before running verify_all.ps1."
        exit 1
    }
    foreach ($t in @("analysis_tailcall", "elf_bss", "codegen_fallthrough", "codegen_labels")) {
        Invoke-Step "Python test: tests/$t.py" {
            & $Py "tests/$t.py" --recompiler $eeRecomp
        }
    }

    $vuRecomp = Join-Path $BuildDir "vurecomp.exe"
    if (-not (Test-Path $vuRecomp)) {
        Write-Error "Missing $vuRecomp — build vurecomp before running verify_all.ps1."
        exit 1
    }
    Invoke-Step "Python test: tests/vurecomp_incremental.py" {
        & $Py "tests/vurecomp_incremental.py" --vurecomp $vuRecomp
    }

    $chdUnpack = Join-Path $BuildDir "chdunpack.exe"
    if (-not (Test-Path $chdUnpack)) {
        Write-Error "Missing $chdUnpack — build chdunpack before running verify_all.ps1."
        exit 1
    }
    Invoke-Step "Python test: tests/chd_check.py" {
        & $Py "tests/chd_check.py" --chdunpack $chdUnpack
    }

    # 4. Pure Python regression suites (exact CI list)
    foreach ($pt in @(
        "nocturne_update_test",
        "sh2_dc_test",
        "fan_translation_test",
        "mod_studio_test",
        "nocturne_mods_test",
        "setup_installer_test",
        "sync_credits_test",
        "psx_disc_unpack_test",
        "koudelka_versions_test",
        "koudelka_subtitles_test",
        "ra_hash_test",
        "kdl_ram_diff_test",
        "state_regress_test",
        "ai_player_test"
    )) {
        if (Test-Path "tests/$pt.py") {
            Invoke-Step "Python test: tests/$pt.py" {
                & $Py "tests/$pt.py"
            }
        }
    }

    # 5. Texture converter test
    if (Test-Path "tests/texconv_test.py") {
        $texConv = Join-Path $BuildDir "nfg_texconv.exe"
        if (-not (Test-Path $texConv)) {
            Write-Error "Missing $texConv - build nfg_texconv before running verify_all.ps1."
            exit 1
        }
        Invoke-Step "Python test: tests/texconv_test.py" {
            & $Py "tests/texconv_test.py" --texconv $texConv
        }
    }

    $sw.Stop()
    Write-Host ""
    Write-Host ("[PASS] All Nocturne pre-commit verification checks passed in {0:N1}s." -f $sw.Elapsed.TotalSeconds) -ForegroundColor Green
    exit 0
} finally {
    Pop-Location
}
