# God of War Ragnarok (PPSA08330) CPU sampling on main: which functions queue worker 0 and the draw committer spend time in.
# Run it yourself in PowerShell on your desktop, from the folder that holds main-src and build-main:
#   powershell -ExecutionPolicy Bypass -File run-gow-cpu-samples.ps1 -GamesDir "D:\path\to\folder\with\extracted\game"
# It builds main once in your main-src/build-main (game libraries and the relinker only), runs the game twice in one
# folder (the first run fills the shader cache, the second is measured) with the built-in Windows samplers
# APS5_SAMPLE_WORKER and APS5_SAMPLE_COMMITTER, then names the hottest functions with tools\symbolize_samples.py.
# It writes one file to send back: gow-cpu-samples-summary.txt (function names and sample counts only, no game data).
# It downloads no game files and needs no passwords or keys.
param(
    [Parameter(Mandatory = $true)][string]$GamesDir,
    [string]$Root = (Get-Location).Path,
    [string]$TitleId = "PPSA08330",
    [string]$Ref = "main",
    [string]$Sha = "1ca5651a5d0625b07f1a415466d9f0ec1a8855ef",
    [int]$Seconds = 420,
    [int]$Runs = 2,
    [int]$MidSeconds = 180,
    [int]$CheckEvery = 5,
    [int]$PrivateLimitMiB = 17500,
    [int]$FreeCommitMiB = 1024,
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2

$MainSrc = Join-Path $Root "main-src"
$MainBuild = Join-Path $Root "build-main"
$OutDir = Join-Path $Root "gow-cpu-samples"
$SummaryPath = Join-Path $Root "gow-cpu-samples-summary.txt"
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
    foreach ($key in @("APS5_ASYNC_DRAW_COMPILE", "APS5_TRACE_ALL_PHASES", "APS5_STAGING_POOL_MIB", "APS5_TRACE_HOST_MEMORY", "APS5_PROFILE_DRAW", "APS5_PROFILE_COLD_INDIRECT", "ANYPS5_SCREENSHOTS", "APS5_SCREENSHOT_TRIGGER")) { $envAll[$key] = $null }
    $envAll["APS5_DISPATCH_CACHE_BYTES"] = "268435456"
    $samples = Join-Path $dir "samples"
    New-Item -ItemType Directory -Force -Path $samples | Out-Null
    $envAll["APS5_SAMPLE_WORKER"] = Join-Path $samples "worker.txt"
    $envAll["APS5_SAMPLE_COMMITTER"] = Join-Path $samples "committer.txt"
    foreach ($key in $extraEnv.Keys) { $envAll[$key] = $extraEnv[$key] }
    $saved = @{}
    foreach ($key in $envAll.Keys) {
        $saved[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
        [Environment]::SetEnvironmentVariable($key, $envAll[$key], "Process")
    }
    $pyArgs = @((Join-Path $MainSrc "tools\title_run.py"), "--games", $GamesDir, "--build", $MainBuild,
        "--out", $dir, "--runs", "$Runs", "--seconds", "$Seconds", "--note", "$label", $TitleId)
    $line = ($pyArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join " "
    $process = Start-Process -FilePath $script:Python -ArgumentList $line -WorkingDirectory $MainSrc `
        -RedirectStandardOutput (Join-Path $dir "title_run.out.log") -RedirectStandardError (Join-Path $dir "title_run.err.log") `
        -NoNewWindow -PassThru
    $null = $process.Handle
    $peakPrivate = 0L; $lowestFree = [int]::MaxValue; $guard = ""; $tick = 0
    $firstPid = 0; $secondStart = -1; $midCopied = $false
    while (-not $process.HasExited) {
        Start-Sleep -Seconds 1
        $tick++
        $games = @(Get-Process -Name $TitleId -ErrorAction SilentlyContinue)
        $currentPrivate = 0L
        foreach ($game in $games) {
            try {
                $game.Refresh()
                if ($game.PrivateMemorySize64 -gt $currentPrivate) { $currentPrivate = $game.PrivateMemorySize64 }
                if ($game.PrivateMemorySize64 -gt $peakPrivate) { $peakPrivate = $game.PrivateMemorySize64 }
            } catch { }
        }
        foreach ($game in $games) {
            if ($firstPid -eq 0) { $firstPid = $game.Id }
            elseif ($game.Id -ne $firstPid -and $secondStart -lt 0) { $secondStart = $tick }
        }
        if (-not $midCopied -and $secondStart -ge 0 -and ($tick - $secondStart) -ge $MidSeconds) {
            foreach ($name in @("worker", "committer")) {
                foreach ($suffix in @(".txt", ".collapsed.txt")) {
                    $from = Join-Path $samples "$name$suffix"
                    if (Test-Path $from) { Copy-Item $from (Join-Path $samples "$name.mid$suffix") -Force }
                }
            }
            $midCopied = $true
        }
        if ($games.Count -eq 0 -or ($tick % $CheckEvery) -ne 0) { continue }
        $free = Get-FreeCommitMiB
        if ($free -ge 0 -and $free -lt $lowestFree) { $lowestFree = $free }
        $privateMiB = [int]($currentPrivate / 1MB)
        if ($privateMiB -gt $PrivateLimitMiB -or ($free -ge 0 -and $free -lt $FreeCommitMiB)) {
            $guard += "memory guard after $tick s (private $privateMiB MiB, free commit $free MiB); "
            foreach ($game in $games) { try { Stop-Process -Id $game.Id -Force } catch { } }
        }
    }
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key], "Process") }
    $logs = @(Get-ChildItem -Path $dir -Recurse -File -Include *.log -ErrorAction SilentlyContinue)
    $stall = @()
    $diskCache = @($logs | Select-String -SimpleMatch "[shader-disk-cache] (10 s)" | ForEach-Object { "$(Split-Path (Split-Path $_.Path -Parent) -Leaf): $($_.Line)" })
    if ($lowestFree -eq [int]::MaxValue) { $lowestFree = -1 }
    return [pscustomobject]@{ Label = $label; Dir = $dir; Stall = $stall; Samples = $samples; MidCopied = $midCopied; DiskCache = $diskCache; Exit = $process.ExitCode;
        PeakPrivateMiB = [int]($peakPrivate / 1MB); LowestFreeMiB = $lowestFree; Guard = $guard }
}

if (-not (Test-Path $GamesDir)) { Stop-Test "GamesDir not found: $GamesDir" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Add-Line "AnyPS5 God of War Ragnarok CPU sampling on main"
Add-Line "Date: $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
Add-Line "Title: $TitleId, $Runs runs of $Seconds s in one folder (run1 fills the shader cache, run2 measured from $MidSeconds s to the end), samplers on queue worker 0 and the draw committer"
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
Add-Line "Built: $Ref at $built"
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

Write-Host "== Running the game twice with the CPU samplers =="
$run = Run-Game "cpu" @{}
$note = if ($run.Guard) { $run.Guard } else { "ran to the end or exited by itself" }
Add-Line ("cpu: exit {0}, peak private {1} MiB, lowest free commit {2} MiB, steady-state copy taken: {3}, {4}" -f $run.Exit, $run.PeakPrivateMiB, $run.LowestFreeMiB, $run.MidCopied, $note)
Save-Summary

$libDirs = @(Get-ChildItem -Path $run.Dir -Recurse -File -Include *.prx, *.dll, *.exe -ErrorAction SilentlyContinue | ForEach-Object { $_.DirectoryName } | Sort-Object -Unique)
$libArgs = @()
foreach ($d in $libDirs) { $libArgs += @("--libs", $d) }
foreach ($name in @("worker", "committer")) {
    $file = Join-Path $run.Samples "$name.collapsed.txt"
    $mid = Join-Path $run.Samples "$name.mid.collapsed.txt"
    Add-Line ""
    if (-not (Test-Path $file)) { Add-Line "== $name: no sample file was written =="; continue }
    $symArgs = @((Join-Path $MainSrc "tools\symbolize_samples.py"), $file) + $libArgs + @("--demangle", "--top", "40")
    if (Test-Path $mid) { $symArgs += @("--since", $mid); Add-Line "== $name: hottest functions, run 2 from $MidSeconds s to the end ==" }
    else { Add-Line "== $name: hottest functions, whole last run (no steady-state copy) ==" }
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $output = & $script:Python @symArgs 2>&1 | ForEach-Object { "$_" }
    $ErrorActionPreference = $previousPreference
    foreach ($l in $output) { Add-Line "$l" }
    Save-Summary
}

Restore-Source

Add-Line ""
Add-Line "== title_run report =="
foreach ($l in @(Get-Content (Join-Path $run.Dir "title_run.out.log") -ErrorAction SilentlyContinue | Select-Object -First 40)) { Add-Line "$l" }
Add-Line "RESULT: DONE"
Save-Summary
Write-Host ""
Write-Host "Send this file: $SummaryPath" -ForegroundColor Yellow
