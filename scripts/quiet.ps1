<#
.SYNOPSIS
Runs a build, test or the pre-commit gate and prints only what matters: the failing lines and a one-line result.
The full output goes to a log in %TEMP% so nothing is lost.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts/quiet.ps1 build build/dev-d nfg_psx nocturne_launcher
powershell -ExecutionPolicy Bypass -File scripts/quiet.ps1 test build/engine
powershell -ExecutionPolicy Bypass -File scripts/quiet.ps1 verify            # add -IncludeStress for GS work
powershell -ExecutionPolicy Bypass -File scripts/quiet.ps1 verify -IncludeStress

.NOTES
build  : ninja -j 2 in <dir> (env.ps1 is loaded so windres works). Extra args are targets.
test   : ctest --output-on-failure in <dir>. Extra args go to ctest (e.g. -R nfg_psx).
verify : scripts/verify_all.ps1. Extra args are passed through; a bare dir ("verify build/dev-d") becomes -BuildDir.
         [PASS] needs exit 0 and verify_all's final pass line in the log, and names the build dir the tests ran from.
Exit code is the wrapped command's. -ShowWarnings also shows compiler warnings. -MaxShown caps the printed lines (default 60).
Parameter names avoid ctest/ninja flag prefixes (-R, -E, -L, -j) so those pass straight through.
#>
param(
    [Parameter(Mandatory = $true, Position = 0)][ValidateSet("build", "test", "verify")][string]$Mode,
    [Parameter(Position = 1)][string]$Dir = "",
    [switch]$ShowWarnings,
    [int]$MaxShown = 60,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$PassThru = @()
)

$ErrorActionPreference = "Continue"
$RepoRoot = Split-Path -Parent $PSScriptRoot
# Tools live in the main checkout, also when this runs from a worktree.
$Main = $RepoRoot
try {
    $common = & git -C $RepoRoot rev-parse --path-format=absolute --git-common-dir 2>$null
    if ($LASTEXITCODE -eq 0 -and $common) { $Main = Split-Path $common }
} catch {}
$Portable = Join-Path $Main "tools/portable"

# PowerShell 5.1 wraps native stderr in ErrorRecord noise, so native tools go through cmd for a clean log.
function Invoke-Logged([string]$exe, [string[]]$argv, [string]$logPath) {
    $q = ($argv | ForEach-Object { if ($_ -match '[\s"|&<>^()]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
    & cmd /c "`"`"$exe`" $q > `"$logPath`" 2>&1`""
    return $LASTEXITCODE
}

# The PID keeps two runs started in the same second (or by two sessions) from sharing a log.
$log = Join-Path $env:TEMP ("nfg_quiet_{0}_{1}_{2}.log" -f $Mode, (Get-Date -Format "yyyyMMdd_HHmmss"), $PID)
$t0 = Get-Date
$summary = $null

switch ($Mode) {
    "build" {
        if (-not $Dir) { Write-Host "[FAIL] build needs a build dir"; exit 2 }
        . (Join-Path $Portable "env.ps1") *> $null
        $ninja = Join-Path $Portable "ninja/ninja.exe"
        $code = Invoke-Logged $ninja (@("-C", $Dir, "-j", "2") + $PassThru) $log
        $pattern = 'error:|FAILED:|LLVM ERROR|undefined reference|ninja: error|cannot open|out of memory'
    }
    "test" {
        if (-not $Dir) { Write-Host "[FAIL] test needs a build dir"; exit 2 }
        $ctest = Join-Path $Portable "cmake/bin/ctest.exe"
        $code = Invoke-Logged $ctest (@("--test-dir", $Dir, "--output-on-failure") + $PassThru) $log
        $pattern = '\*\*\*Failed|\*\*\*Exception|\(Failed\)|\(Not Run\)|\(Timeout\)|FAIL|assert|tests passed|error'
    }
    "verify" {
        $script = Join-Path $RepoRoot "scripts/verify_all.ps1"
        # "verify build/dev-d" binds the dir to -Dir; hand it on as -BuildDir instead of dropping it.
        $verifyArgs = @($PassThru)
        if ($Dir -and -not ($verifyArgs | Where-Object { $_ -like '-BuildDir*' })) { $verifyArgs = @("-BuildDir", $Dir) + $verifyArgs }
        $code = Invoke-Logged "powershell" (@("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $script) + $verifyArgs) $log
        $pattern = '\[FAIL\]|error:|FAILED|Traceback|AssertionError|\*\*\*Failed|Error:'
        # Exit 0 alone is not proof: only verify_all's closing line says every step ran.
        $passLine = Select-String -Path $log -Pattern '^\[PASS\] All Nocturne pre-commit verification checks passed' -ErrorAction SilentlyContinue | Select-Object -Last 1
        if ($code -eq 0 -and -not $passLine) {
            Write-Host "  verify_all exited 0 but its log has no final [PASS] line, so the run did not finish"
            $code = 1
        }
        # Say which build dir the CTest step used, so a run against the wrong one is visible.
        $ctestLine = Select-String -Path $log -Pattern '^==> C\+\+ CTest suite .* in (.+)$' -ErrorAction SilentlyContinue | Select-Object -Last 1
        if ($ctestLine) { $summary = "tests from $($ctestLine.Matches[0].Groups[1].Value)" }
    }
}
if ($ShowWarnings) { $pattern = "$pattern|warning:" }

$secs = [int]((Get-Date) - $t0).TotalSeconds
$hits = @(Select-String -Path $log -Pattern $pattern -ErrorAction SilentlyContinue | ForEach-Object { $_.Line.TrimEnd() })
# A ctest pass still prints "100% tests passed"; keep that one line, drop it from the failure list.
if (-not $summary) { $summary = $hits | Where-Object { $_ -match 'tests passed' } | Select-Object -Last 1 }
$hits = @($hits | Where-Object { $_ -notmatch '100% tests passed|0 tests failed' } | Select-Object -Unique)

if ($code -eq 0) {
    if ($ShowWarnings -and $hits.Count -gt 0) { $hits | Select-Object -First $MaxShown | ForEach-Object { Write-Host "  $_" } }
    $extra = if ($summary) { " ($($summary.Trim()))" } else { "" }
    Write-Host "[PASS] $Mode in ${secs}s$extra"
    Remove-Item $log -ErrorAction SilentlyContinue
} else {
    $hits | Select-Object -First $MaxShown | ForEach-Object { Write-Host "  $_" }
    if ($hits.Count -gt $MaxShown) { Write-Host "  ... $($hits.Count - $MaxShown) more" }
    if ($hits.Count -eq 0) { Get-Content $log -Tail 15 | ForEach-Object { Write-Host "  $_" } }
    Write-Host "[FAIL] $Mode exit $code in ${secs}s. Full log: $log"
}
exit $code
