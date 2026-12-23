# God of War Ragnarok (PPSA08330) memory test for draft PR 260 (shader SPIR-V kept in the mapped disk cache).
# Run it yourself in PowerShell on your desktop, from the folder that holds main-src and build-main:
#   powershell -ExecutionPolicy Bypass -File run-gow-memory-260.ps1 -GamesDir "D:\path\to\folder\with\extracted\game"
# It builds the branch claude/disk-cache-full-queue once in your main-src/build-main (game libraries and the relinker only),
# runs the game twice with an empty shader cache each time: once with APS5_NO_MAPPED_PREPARED_SHADERS=1 (shaders keep
# their copy in RAM, as on main) and once as built, then puts main-src back.
# It writes one file to send back: gow-memory-260-summary.txt (memory counts only, no game data).
# It downloads no game files and needs no passwords or keys.
param(
    [Parameter(Mandatory = $true)][string]$GamesDir,
    [string]$Root = (Get-Location).Path,
    [string]$TitleId = "PPSA08330",
    [string]$Ref = "claude/disk-cache-full-queue",
    [string]$Sha = "095d00b857815ea9e2fc1b95a9d95b1ea8e891ef",
    [int]$Seconds = 420,
    [int]$CheckEvery = 5,
    [int]$PrivateLimitMiB = 17500,
    [int]$FreeCommitMiB = 1024,
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2

$MainSrc = Join-Path $Root "main-src"
$MainBuild = Join-Path $Root "build-main"
$OutDir = Join-Path $Root "gow-memory-260"
$SummaryPath = Join-Path $Root "gow-memory-260-summary.txt"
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

# Runs title_run.py once with the extra settings,
# samples its memory, and closes it early if Windows runs short of memory.
function Run-Game([string]$label, [hashtable]$extraEnv) {
    $dir = Join-Path $OutDir $label
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $envAll = @{}
    foreach ($key in @("APS5_ASYNC_DRAW_COMPILE", "APS5_TRACE_ALL_PHASES", "APS5_STAGING_POOL_MIB", "APS5_NO_MAPPED_PREPARED_SHADERS", "ANYPS5_SCREENSHOTS", "APS5_SCREENSHOT_TRIGGER")) { $envAll[$key] = $null }
    $envAll["APS5_DISPATCH_CACHE_BYTES"] = "268435456"
    $envAll["APS5_TRACE_HOST_MEMORY"] = "1"
    $envAll["APS5_TRACE_MEMORY_BUDGET"] = "1"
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
        if ($games.Count -eq 0 -or ($tick % $CheckEvery) -ne 0) { continue }
        $free = Get-FreeCommitMiB
        if ($free -ge 0 -and $free -lt $lowestFree) { $lowestFree = $free }
        $privateMiB = [int]($peakPrivate / 1MB)
        if ([string]::IsNullOrEmpty($guard) -and ($privateMiB -gt $PrivateLimitMiB -or ($free -ge 0 -and $free -lt $FreeCommitMiB))) {
            $guard = "memory guard after $tick s (private $privateMiB MiB, free commit $free MiB)"
            foreach ($game in $games) { try { Stop-Process -Id $game.Id -Force } catch { } }
        }
    }
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key], "Process") }
    $logs = @(Get-ChildItem -Path $dir -Recurse -File -Include *.log -ErrorAction SilentlyContinue)
    $stall = @($logs | Select-String -Pattern "\[heap-owners\]|\[hostmem-split\]" | ForEach-Object { $_.Line.Substring(0, [Math]::Min(1500, $_.Line.Length)) })
    $diskCache = @($logs | Select-String -SimpleMatch "[shader-disk-cache] (10 s)" | ForEach-Object { $_.Line })
    $gpuMemory = @($logs | Select-String -SimpleMatch "[gpu-memory]" | ForEach-Object { $_.Line })
    $lastReport = -1
    for ($i = 0; $i -lt $gpuMemory.Count; $i++) { if ($gpuMemory[$i] -match "\[gpu-memory\] heap=0 budget=") { $lastReport = $i } }
    $gpuMemoryLast = if ($lastReport -ge 0) { @($gpuMemory[$lastReport..($gpuMemory.Count - 1)] | Select-Object -First 80) } else { @() }
    if ($lowestFree -eq [int]::MaxValue) { $lowestFree = -1 }
    return [pscustomobject]@{ Label = $label; Dir = $dir; Stall = $stall; DiskCache = $diskCache; GpuMemory = $gpuMemoryLast; Exit = $process.ExitCode;
        PeakPrivateMiB = [int]($peakPrivate / 1MB); LowestFreeMiB = $lowestFree; Guard = $guard }
}

if (-not (Test-Path $GamesDir)) { Stop-Test "GamesDir not found: $GamesDir" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Add-Line "AnyPS5 God of War Ragnarok memory test: PR 260, shaders in RAM vs in the mapped cache"
Add-Line "Date: $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
Add-Line "Title: $TitleId, two runs of $Seconds s (heap, then mapped), APS5_TRACE_HOST_MEMORY=1 + APS5_TRACE_MEMORY_BUDGET=1, empty shader cache each run"
Add-Line "Memory guard at private $PrivateLimitMiB MiB or free commit $FreeCommitMiB MiB"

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
Add-Line "Built: $Ref at $built (main 1ca5651a5d0 + PR 260)"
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

$results = @()
foreach ($variant in @("heap", "mapped")) {
    Write-Host "== Running the game: $variant =="
    $extra = if ($variant -eq "heap") { @{ "APS5_NO_MAPPED_PREPARED_SHADERS" = "1" } } else { @{} }
    $run = Run-Game $variant $extra
    $results += $run
    $note = if ($run.Guard) { $run.Guard } else { "ran to the end or exited by itself" }
    Add-Line ("{0}: exit {1}, peak private {2} MiB, lowest free commit {3} MiB, {4}" -f $variant, $run.Exit, $run.PeakPrivateMiB, $run.LowestFreeMiB, $note)
    Save-Summary
}

Restore-Source

foreach ($r in $results) {
    Add-Line ""
    Add-Line "== $($r.Label): title_run report =="
    foreach ($l in @(Get-Content (Join-Path $r.Dir "title_run.out.log") -ErrorAction SilentlyContinue | Select-Object -First 40)) { Add-Line "$l" }
    Add-Line ""
    Add-Line "== $($r.Label): [heap-owners] and [hostmem-split] lines =="
    foreach ($l in $r.Stall) { Add-Line "$l" }
    Add-Line ""
    Add-Line "== $($r.Label): [shader-disk-cache] lines =="
    foreach ($l in $r.DiskCache) { Add-Line "$l" }
    Add-Line ""
    Add-Line "== $($r.Label): last [gpu-memory] report (Vulkan memory by heap and category) =="
    foreach ($l in $r.GpuMemory) { Add-Line "$l" }
}
Add-Line "RESULT: DONE"
Save-Summary
Write-Host ""
Write-Host "Send this file: $SummaryPath" -ForegroundColor Yellow
