# God of War Ragnarok (PPSA08330) picture test for draft PRs 256, 257 and 258 (mesh wave LDS order, mesh ended waves, mesh all-zero position clip),
# 261 (vertex fetch draw offset guards), 262 (digest alias memo), 263 (dispatch cache pending units), 264 (layered mip write ranges)
# 265 (storage images before completion labels), 266 (sparse decommitted piece read as zeros), 267 (dispatch-cache relocation),
# 268 (null descriptor keyed on its own fields), 269 (pending unit scans), 270 (Windows write walk retry + layer coalesce),
# 271 (whole-window buffers by GPU address), 272 (result memo counted once), 273 (array layer refresh proof)
# 274 (recompiler pass speedups), 275 (buffer stores through 2 GiB views),
# 277 (flush before a draw reuses its space), 278 (pitch in SurfaceKey), 279 (DST_SEL on formatted buffer stores),
# 280 (expanded HTILE multisample depth), 281 (wireframe depth bias), 282 (cube limit for table images), 283 (SIMD index range scan)
# and 284 (cached shadow BDA overlays). 278 also has upstream's two follow-up fixes.
# 261-284 are ports from upstream. 276 is left out: upstream reverted it (a race).
# Run it yourself in PowerShell on your desktop, from the folder that holds main-src and build-main:
#   powershell -ExecutionPolicy Bypass -File run-gow-picture-256-258.ps1 -GamesDir "D:\path\to\folder\with\extracted\game"
# It builds the branch claude/gow-fixes-combined-10 (main + 256 + 257 + 258 + 261 to 284, without 276) once in your main-src/build-main
# (game libraries and the relinker only), then runs the game several times, switching between:
#   all-on    : the branch as built
#   clip-off  : the same build with APS5_NO_MESH_ZERO_POSITION_CLIP=1 (only PR 258 off)
#   all-off   : the same build with the three mesh switches, APS5_NO_DIGEST_ALIAS_MEMO=1, APS5_NO_DISPATCH_RELOCATION=1 and APS5_NO_SHADOW_OVERLAY_CACHE=1 set
#               (261, 263-266, 268-275 and 277-283 left, which have no switch)
# Every run takes a screenshot every few seconds. Afterwards main-src goes back to the commit it was on.
# It writes one file to send back: gow-picture-summary.txt. The screenshots stay on your PC.
# It downloads no game files and needs no passwords or keys.
param(
    [Parameter(Mandatory = $true)][string]$GamesDir,
    [string]$Root = (Get-Location).Path,
    [string]$TitleId = "PPSA08330",
    [string]$Ref = "claude/gow-fixes-combined-10",
    [string]$Sha = "735ade0937cc5fe9bfe69ca2b582c05a5432d691",
    [int]$Seconds = 420,
    [int]$Rounds = 2,
    [int]$ShotEvery = 5,
    [int]$PrivateLimitMiB = 17500,
    [int]$FreeCommitMiB = 1024,
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2

$MainSrc = Join-Path $Root "main-src"
$MainBuild = Join-Path $Root "build-main"
$OutDir = Join-Path $Root "gow-picture-256-258"
$SummaryPath = Join-Path $Root "gow-picture-summary.txt"
$Summary = New-Object System.Collections.Generic.List[string]
$script:OriginalHead = ""
$script:OriginalBranch = ""

function Add-Line([string]$text) { $Summary.Add($text); Write-Host $text }
function Save-Summary { Set-Content -Path $SummaryPath -Value $Summary -Encoding UTF8 }
function Restore-Source {
    if ([string]::IsNullOrEmpty($script:OriginalHead)) { return }
    $target = if ([string]::IsNullOrEmpty($script:OriginalBranch)) { $script:OriginalHead } else { $script:OriginalBranch }
    & git -C $MainSrc checkout $target | Out-Host
    & git -C $MainSrc submodule update --init --recursive | Out-Host
    Add-Line "main-src put back on $target"
    $script:OriginalHead = ""
}
function Stop-Test([string]$reason) {
    Add-Line ""
    Add-Line "RESULT: STOPPED - $reason"
    Restore-Source
    Save-Summary
    Write-Host "Stopped: $reason" -ForegroundColor Red
    Write-Host "Send this file: $SummaryPath" -ForegroundColor Yellow
    exit 1
}
function Invoke-Git([string[]]$GitArgs) {
    & git -C $MainSrc @GitArgs
    if ($LASTEXITCODE -ne 0) { Stop-Test "git $($GitArgs -join ' ') failed in $MainSrc" }
}
function Read-Cache([string]$build) {
    $cache = @{}
    $file = Join-Path $build "CMakeCache.txt"
    if (-not (Test-Path $file)) { return $cache }
    foreach ($line in Get-Content $file) {
        if ($line -match '^([A-Za-z0-9_.+-]+):([A-Z]+)=(.*)$') { $cache[$Matches[1]] = $Matches[3] }
    }
    return $cache
}
function Get-CacheValue($cache, [string]$name) { if ($cache.ContainsKey($name)) { return $cache[$name] } return "" }
function Get-FreeCommitMiB {
    try { return [int]((Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory / 1024) } catch { return -1 }
}

# Runs title_run.py once, asks the game for a screenshot every $ShotEvery seconds,
# samples its memory, and closes it early if Windows runs short of memory.
function Run-Game([string]$label, [hashtable]$extraEnv) {
    $dir = Join-Path $OutDir $label
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $shots = Join-Path $dir "shots"
    New-Item -ItemType Directory -Force -Path $shots | Out-Null
    $trigger = Join-Path $dir "shot.trigger"
    $envAll = @{}
    foreach ($key in @("APS5_ASYNC_DRAW_COMPILE", "APS5_TRACE_ALL_PHASES", "APS5_STAGING_POOL_MIB", "APS5_NO_MESH_WAVE_LDS", "APS5_NO_MESH_ENDED_WAVES", "APS5_NO_MESH_ZERO_POSITION_CLIP", "APS5_NO_DIGEST_ALIAS_MEMO", "APS5_NO_DISPATCH_RELOCATION", "APS5_NO_SHADOW_OVERLAY_CACHE", "APS5_TRACE_HOST_MEMORY")) { $envAll[$key] = $null }
    $envAll["APS5_DISPATCH_CACHE_BYTES"] = "268435456"
    $envAll["ANYPS5_SCREENSHOTS"] = $shots
    $envAll["APS5_SCREENSHOT_TRIGGER"] = $trigger
    foreach ($key in $extraEnv.Keys) { $envAll[$key] = $extraEnv[$key] }
    $saved = @{}
    foreach ($key in $envAll.Keys) {
        $saved[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
        [Environment]::SetEnvironmentVariable($key, $envAll[$key], "Process")
    }
    $pyArgs = @((Join-Path $MainSrc "tools\title_run.py"), "--games", $GamesDir, "--build", $MainBuild,
        "--out", $dir, "--runs", "1", "--seconds", "$Seconds", "--note", "$label", $TitleId)
    $line = ($pyArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join " "
    $process = Start-Process -FilePath $script:Python -ArgumentList $line -WorkingDirectory $MainSrc `
        -RedirectStandardOutput (Join-Path $dir "title_run.out.log") -RedirectStandardError (Join-Path $dir "title_run.err.log") `
        -NoNewWindow -PassThru
    $null = $process.Handle
    $peakPrivate = 0L; $lowestFree = [int]::MaxValue; $guard = ""; $tick = 0
    while (-not $process.HasExited) {
        Start-Sleep -Seconds 1
        $tick++
        $games = @(Get-Process -Name $TitleId -ErrorAction SilentlyContinue)
        foreach ($game in $games) {
            try {
                $game.Refresh()
                if ($game.PrivateMemorySize64 -gt $peakPrivate) { $peakPrivate = $game.PrivateMemorySize64 }
            } catch { }
        }
        if ($games.Count -eq 0 -or ($tick % $ShotEvery) -ne 0) { continue }
        if (-not (Test-Path $trigger)) { New-Item -ItemType File -Path $trigger -Force | Out-Null }
        $free = Get-FreeCommitMiB
        if ($free -ge 0 -and $free -lt $lowestFree) { $lowestFree = $free }
        $privateMiB = [int]($peakPrivate / 1MB)
        if ([string]::IsNullOrEmpty($guard) -and ($privateMiB -gt $PrivateLimitMiB -or ($free -ge 0 -and $free -lt $FreeCommitMiB))) {
            $guard = "memory guard after $tick s (private $privateMiB MiB, free commit $free MiB)"
            foreach ($game in $games) { try { Stop-Process -Id $game.Id -Force } catch { } }
        }
    }
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key], "Process") }
    $count = @(Get-ChildItem -Path $shots -Filter *.png -ErrorAction SilentlyContinue).Count
    if ($lowestFree -eq [int]::MaxValue) { $lowestFree = -1 }
    return [pscustomobject]@{ Label = $label; Dir = $dir; Shots = $shots; ShotCount = $count; Exit = $process.ExitCode;
        PeakPrivateMiB = [int]($peakPrivate / 1MB); LowestFreeMiB = $lowestFree; Guard = $guard }
}

if (-not (Test-Path $GamesDir)) { Stop-Test "GamesDir not found: $GamesDir" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Add-Line "AnyPS5 God of War Ragnarok picture test: PRs 256 + 257 + 258 on and off in one build"
Add-Line "Date: $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
Add-Line "Title: $TitleId, $Rounds rounds of 3 runs (all-on, clip-off, all-off), $Seconds s each, a screenshot every $ShotEvery s"
Add-Line "All runs: APS5_DISPATCH_CACHE_BYTES=268435456, memory guard at private $PrivateLimitMiB MiB or free commit $FreeCommitMiB MiB"

$mainCache = Read-Cache $MainBuild
if ($mainCache.Count -eq 0) { Stop-Test "build-main has no CMakeCache.txt; run this from the folder that holds main-src and build-main" }
$script:Cmake = Get-CacheValue $mainCache "CMAKE_COMMAND"
if (-not $script:Cmake -or -not (Test-Path $script:Cmake)) { $script:Cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not $script:Cmake) { Stop-Test "cmake was not found" }
$script:Python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $script:Python) { $script:Python = (Get-Command py -ErrorAction SilentlyContinue).Source }
if (-not $script:Python) { Stop-Test "python was not found" }
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Stop-Test "git was not found" }
$script:MultiConfig = $mainCache.ContainsKey("CMAKE_CONFIGURATION_TYPES")
foreach ($tool in @((Get-CacheValue $mainCache "CMAKE_CXX_COMPILER"), (Get-CacheValue $mainCache "CMAKE_MAKE_PROGRAM"))) {
    if ($tool -and (Test-Path $tool)) {
        $toolDir = (Split-Path $tool).Replace('/', '\')
        if (($env:PATH -split ';') -notcontains $toolDir) { $env:PATH = "$toolDir;$env:PATH" }
    }
}
if (& git -C $MainSrc status --porcelain --untracked-files=no --ignore-submodules) { Stop-Test "main-src has local changes; commit or stash them first" }
if (@(Get-Process -Name $TitleId -ErrorAction SilentlyContinue).Count -gt 0) { Stop-Test "$TitleId is already running; close it first" }

$script:OriginalHead = (& git -C $MainSrc rev-parse HEAD).Trim()
$branch = & git -C $MainSrc symbolic-ref -q --short HEAD
if ($LASTEXITCODE -eq 0 -and $branch) { $script:OriginalBranch = "$branch".Trim() }

Write-Host "== Fetching $Ref =="
Invoke-Git @("fetch", "origin", $Ref)
$remote = (& git -C $MainSrc rev-parse FETCH_HEAD).Trim()
if ($remote -ne $Sha) { Stop-Test "$Ref on GitHub is now $remote, expected $Sha (ask Claude for an updated script)" }
Invoke-Git @("checkout", "--detach", $Sha)
Invoke-Git @("submodule", "update", "--init", "--recursive")
$built = (& git -C $MainSrc rev-parse HEAD).Trim()
if ($built -ne $Sha) { Stop-Test "main-src is at $built, expected $Sha" }
Add-Line "Built: $Ref at $built (main 1ca5651a5d0 + PRs 256-258 and 261-284, without 276)"
& $script:Cmake -S $MainSrc -B $MainBuild | Out-Host
if ($LASTEXITCODE -ne 0) { Stop-Test "configure failed" }
$watch = [System.Diagnostics.Stopwatch]::StartNew()
$buildArgs = @("--build", $MainBuild, "--parallel", "--target", "libs", "relinker")
if ($script:MultiConfig) { $buildArgs += @("--config", $Config) }
& $script:Cmake @buildArgs | Out-Host
if ($LASTEXITCODE -ne 0) { Stop-Test "build failed (see the build output above)" }
$watch.Stop()
Add-Line "Built the game libraries and the relinker in $([int]$watch.Elapsed.TotalMinutes) min"
Save-Summary

$variants = [ordered]@{
    "all-on" = @{};
    "clip-off" = @{ "APS5_NO_MESH_ZERO_POSITION_CLIP" = "1" };
    "all-off" = @{ "APS5_NO_MESH_WAVE_LDS" = "1"; "APS5_NO_MESH_ENDED_WAVES" = "1"; "APS5_NO_MESH_ZERO_POSITION_CLIP" = "1"; "APS5_NO_DIGEST_ALIAS_MEMO" = "1"; "APS5_NO_DISPATCH_RELOCATION" = "1"; "APS5_NO_SHADOW_OVERLAY_CACHE" = "1" }
}
$results = @()
for ($round = 1; $round -le $Rounds; $round++) {
    foreach ($variant in $variants.Keys) {
        $label = "$variant-$round"
        Write-Host "== Running the game: $label =="
        $extra = $variants[$variant]
        $run = Run-Game $label $extra
        $results += $run
        $note = if ($run.Guard) { $run.Guard } else { "ran to the end or exited by itself" }
        Add-Line ("{0}: exit {1}, {2} screenshots, peak private {3} MiB, lowest free commit {4} MiB, {5}" -f $label, $run.Exit, $run.ShotCount, $run.PeakPrivateMiB, $run.LowestFreeMiB, $note)
        Save-Summary
    }
}

Restore-Source

foreach ($r in $results) {
    Add-Line ""
    Add-Line "== title_run report for $($r.Label) =="
    foreach ($l in @(Get-Content (Join-Path $r.Dir "title_run.out.log") -ErrorAction SilentlyContinue | Select-Object -First 40)) { Add-Line "$l" }
}

Add-Line ""
Add-Line "== Screenshot folders =="
foreach ($r in $results) { Add-Line "  $($r.Label): $($r.Shots)" }
Add-Line ""
Add-Line "Your notes (please fill in for each run): stretched triangles that meet at the screen center?"
Add-Line "A thin diagonal line? A big orange or white flare? Note the run name and roughly when."
foreach ($r in $results) { Add-Line "  $($r.Label): " }
Add-Line "RESULT: DONE"
Save-Summary
Write-Host ""
Write-Host "Look at the screenshots in: $OutDir" -ForegroundColor Yellow
Write-Host "Send this file: $SummaryPath" -ForegroundColor Yellow
