# AnyPS5 morning test for the overnight cloud work of Dec 23-24 (branch claude/night-combined-10).
# The branch is main 1ca5651a5d0 + draft PRs 291-293 (ordered count, switch off), 294, 295, 297, 298, 299 + 308, 300, 301 + 306,
# 303, 304, 307, 309, 310 + 312, 311, 313 and 314 (314 replaces 296; all its switches are off by default),
# plus the speed ports 315 (image table reuse), 316 (queue 0 builds pipelines ahead), 317 (submit trace text),
# 318 (stores into the scratch and LDS apertures are not guest writes), 319 (shader registration without the process lock),
# 320 (buffer pool keeps released buffers a little longer), 321 (fewer allocations while translating shaders)
# 322 (cold empty indirect dispatches build their pipeline in the background, switch off by default)
# 323 (the heap cache releases freed large blocks it kept past an age, switch off by default),
# 324 (shader registration decode moved off game threads), 325 (texture fast revalidation), 326 (mesh shaders on the bindless heap),
# 327 (store-pages variant built outside the GPU mutex) and 328 (split call table reuse, only with APS5_SPLIT_TABLE_CALLS).
# Run it yourself in PowerShell on your desktop, from the folder that holds main-src and build-main:
#   powershell -ExecutionPolicy Bypass -File run-night-tests.ps1 -GamesDir "D:\path\to\folder\with\extracted\games"
# Memory guard: the game is closed when its private memory passes -PrivateLimitMiB (default 17500).
#   After the RAM upgrade to 32 GB, raise it, for example:  -PrivateLimitMiB 28000
# To run only some runs:  -Only base,bounds   (names are listed under $GowVariants and $AstroVariants below)
# To skip Astro Bot:      -SkipAstro
# It builds the branch once in your main-src/build-main (game libraries and the relinker only), runs God of War Ragnarok
# once per variant (9 runs) and Astro Bot three times, then puts main-src back on the commit it was on.
# The "base" run also samples the CPU of the queue worker and the draw committer and lists their hottest functions.
# It writes one file to send back: night-tests-summary.txt, in the run folder on the games drive and a copy in C:\anyps5-tests. Screenshots and full logs stay on your PC.
# It downloads no game files and needs no passwords or keys.
param(
    [Parameter(Mandatory = $true)][string]$GamesDir,
    [string]$Root = (Get-Location).Path,
    # Where the run folders go (screenshots, logs and the game files title_run.py links in).
    # Empty means "anyps5-tests" on the drive of -GamesDir, so the 66 GB game is linked, never copied.
    [string]$OutRoot = "",
    # Where a copy of night-tests-summary.txt is also kept.
    [string]$SummaryCopyDir = "C:\anyps5-tests",
    [string]$GowTitleId = "PPSA08330",
    [string]$AstroTitleId = "PPSA21567",
    [string]$Ref = "claude/night-combined-10",
    [string]$Sha = "e25da3eac47f14efb69bca4a34df3985e879fc17",
    [int]$Seconds = 420,
    [int]$AstroSeconds = 300,
    [int]$Rounds = 1,
    [int]$ShotEvery = 5,
    [int]$SampleFromSeconds = 180,
    [int]$PrivateLimitMiB = 17500,
    [int]$FreeCommitMiB = 1024,
    [string[]]$Only = @(),
    [switch]$SkipAstro,
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2

$MainSrc = Join-Path $Root "main-src"
$MainBuild = Join-Path $Root "build-main"
if (-not $OutRoot) {
    if (Test-Path $GamesDir) { $OutRoot = Join-Path ([System.IO.Path]::GetPathRoot((Resolve-Path $GamesDir).Path)) "anyps5-tests" }
    else { $OutRoot = Join-Path $Root "anyps5-tests" }
}
New-Item -ItemType Directory -Force -Path $OutRoot | Out-Null
$OutDir = Join-Path $OutRoot "night-tests"
$SummaryPath = Join-Path $OutRoot "night-tests-summary.txt"
$Summary = New-Object System.Collections.Generic.List[string]
$script:OriginalHead = ""
$script:OriginalBranch = ""

# Every switch any run below sets. Each run clears all of them first, so one run never leaks into the next.
$AllSwitches = @(
    "APS5_VERTEX_MODE1_BOUNDS", "APS5_TRACE_VERTEX_OOB", "APS5_PRESERVE_INSTANCE_ONLY_INDICES",
    "APS5_FLAT_WAVE_LDS_SCOPE", "APS5_TRACE_FLAT_LDS_WRITERS", "ANYPS5_NO_SHADER_CACHE",
    "APS5_VETO_OWN_OVERWRITTEN_LABELS", "APS5_TAKE_WIDE_LABEL_RESETS", "APS5_VETO_WIDE_OWN_LABELS",
    "APS5_DRAW_BINDING_MASK", "APS5_DRAW_RESOURCE_KEY_PROBE", "APS5_DRAW_STAGE_CLASS", "APS5_ORDERED_TURNS",
    "APS5_PROFILE_DRAW", "APS5_CAPTURE_TRACE", "APS5_CAPTURE_TRACE_PREFIXES", "APS5_VIDEOOUT_TELEMETRY_DIR",
    "APS5_TRACE_HOST_MEMORY", "APS5_TRACE_MEMORY_BUDGET", "APS5_HEAP_CACHE_MIB", "APS5_PTHREAD_LEGACY_FORWARDS",
    "APS5_ASYNC_DRAW_COMPILE", "APS5_TRACE_ALL_PHASES", "APS5_STAGING_POOL_MIB", "APS5_NO_GRAPHICS_QUEUE_PIPELINE_PREBUILD", "APS5_NO_ADDRESS_STORE_BOUNDS",
    "APS5_SAMPLE_WORKER", "APS5_SAMPLE_COMMITTER", "APS5_POOL_RELEASE_HYSTERESIS_MS", "APS5_POOL_RETAINED_FLOOR_MIB", "APS5_COLD_INDIRECT_PREBUILD", "APS5_HEAP_CACHE_MAX_AGE_MS", "APS5_BINDLESS_IMAGES")

# God of War Ragnarok runs. "base" is the branch with every new switch off.
$GowVariants = [ordered]@{
    "base"    = @{ "APS5_PROFILE_DRAW" = "1" };
    "speed-off" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_NO_GRAPHICS_QUEUE_PIPELINE_PREBUILD" = "1"; "APS5_NO_ADDRESS_STORE_BOUNDS" = "1"; "APS5_POOL_RELEASE_HYSTERESIS_MS" = "0"; "APS5_POOL_RETAINED_FLOOR_MIB" = "0" };
    "bounds"  = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_VERTEX_MODE1_BOUNDS" = "1"; "APS5_TRACE_VERTEX_OOB" = "1" };
    "indices" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_PRESERVE_INSTANCE_ONLY_INDICES" = "1" };
    "flatlds" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_FLAT_WAVE_LDS_SCOPE" = "1"; "APS5_TRACE_FLAT_LDS_WRITERS" = "1" };
    "labels"  = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_VETO_OWN_OVERWRITTEN_LABELS" = "1"; "APS5_TAKE_WIDE_LABEL_RESETS" = "1"; "APS5_VETO_WIDE_OWN_LABELS" = "1" };
    "speed"   = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_DRAW_BINDING_MASK" = "1"; "APS5_DRAW_RESOURCE_KEY_PROBE" = "1"; "APS5_DRAW_STAGE_CLASS" = "1"; "APS5_COLD_INDIRECT_PREBUILD" = "1" };
    "bindless" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_BINDLESS_IMAGES" = "1" };
    "all-on"  = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_VERTEX_MODE1_BOUNDS" = "1"; "APS5_TRACE_VERTEX_OOB" = "1"; "APS5_PRESERVE_INSTANCE_ONLY_INDICES" = "1";
                   "APS5_FLAT_WAVE_LDS_SCOPE" = "1"; "APS5_VETO_OWN_OVERWRITTEN_LABELS" = "1"; "APS5_TAKE_WIDE_LABEL_RESETS" = "1"; "APS5_VETO_WIDE_OWN_LABELS" = "1";
                   "APS5_DRAW_BINDING_MASK" = "1"; "APS5_DRAW_RESOURCE_KEY_PROBE" = "1"; "APS5_DRAW_STAGE_CLASS" = "1"; "APS5_COLD_INDIRECT_PREBUILD" = "1" }
}
# Not run unless named with -Only: APS5_ORDERED_TURNS can stop the driver with an error on purpose;
# prebuild-off turns only PR 316 off. (speed-off, a normal run, turns 316, 318 and 320 off to compare with base.)
$OptionalGow = [ordered]@{
    "ordered" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_ORDERED_TURNS" = "1" };
    "prebuild-off" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_NO_GRAPHICS_QUEUE_PIPELINE_PREBUILD" = "1" }
}
$CaptureFilter = "flip frame=,present dump=,blit dump=,draw-refused,draw-error"
$AstroVariants = [ordered]@{
    "astro-base"    = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_CAPTURE_TRACE" = "1"; "APS5_CAPTURE_TRACE_PREFIXES" = $CaptureFilter; "APS5_TRACE_HOST_MEMORY" = "1"; "APS5_TRACE_MEMORY_BUDGET" = "1" };
    "astro-heap1024" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_CAPTURE_TRACE" = "1"; "APS5_CAPTURE_TRACE_PREFIXES" = $CaptureFilter; "APS5_TRACE_HOST_MEMORY" = "1"; "APS5_TRACE_MEMORY_BUDGET" = "1"; "APS5_HEAP_CACHE_MIB" = "1024" };
    "astro-maxage" = @{ "APS5_PROFILE_DRAW" = "1"; "APS5_CAPTURE_TRACE" = "1"; "APS5_CAPTURE_TRACE_PREFIXES" = $CaptureFilter; "APS5_TRACE_HOST_MEMORY" = "1"; "APS5_TRACE_MEMORY_BUDGET" = "1"; "APS5_HEAP_CACHE_MAX_AGE_MS" = "5000" }
}
# Log lines copied into the summary (at most a few of each per run).
$Patterns = [ordered]@{
    "vertex-oob"  = "vertex-oob|NUM_RECORDS";
    "flat-lds"    = "flat-lds|FLAT-only|constant-shared|runtime-dependent";
    "draw-speed"  = "\[draws\]|\[rescache\]|\[resources\]";
    "present"     = "\[present\]|\[flip\]|dropped: no free swapchain";
    "memory"      = "\[import-use\]|\[memory\]|budget|host import budget";
    "videoout"    = "\[videoout\]|unregistered buffer|presentation failed";
    "errors"      = "draw-error|draw-refused|vkQueueSubmit|device lost|for its turn|FATAL|Fatal|fatal error|unhandled exception"
}

function Add-Line([string]$text) { $Summary.Add($text); Write-Host $text }
function Save-Summary {
    Set-Content -Path $SummaryPath -Value $Summary -Encoding UTF8
    if ($SummaryCopyDir) {
        try {
            New-Item -ItemType Directory -Force -Path $SummaryCopyDir | Out-Null
            Set-Content -Path (Join-Path $SummaryCopyDir "night-tests-summary.txt") -Value $Summary -Encoding UTF8
        } catch { }
    }
}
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

# Runs title_run.py once, asks for a screenshot every $ShotEvery seconds, samples private memory
# (also at 10, 20 and 60 s), and closes the game early if it passes the memory guard.
function Run-Game([string]$titleId, [int]$seconds, [string]$label, [hashtable]$extraEnv) {
    $dir = Join-Path $OutDir $label
    if (Test-Path $dir) { Rename-Item -Path $dir -NewName ("{0}-old-{1}" -f $label, (Get-Date -Format "yyyyMMdd-HHmmss")) }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $shots = Join-Path $dir "shots"
    New-Item -ItemType Directory -Force -Path $shots | Out-Null
    $trigger = Join-Path $dir "shot.trigger"
    $envAll = @{}
    foreach ($key in $AllSwitches) { $envAll[$key] = $null }
    $envAll["APS5_DISPATCH_CACHE_BYTES"] = "268435456"
    $envAll["ANYPS5_SCREENSHOTS"] = $shots
    $envAll["APS5_SCREENSHOT_TRIGGER"] = $trigger
    foreach ($key in $extraEnv.Keys) { $envAll[$key] = $extraEnv[$key] }
    $samples = Join-Path $dir "samples"
    $sampling = $label.StartsWith("base")
    if ($sampling) {
        New-Item -ItemType Directory -Force -Path $samples | Out-Null
        $envAll["APS5_SAMPLE_WORKER"] = Join-Path $samples "worker.txt"
        $envAll["APS5_SAMPLE_COMMITTER"] = Join-Path $samples "committer.txt"
    } else {
        $envAll["APS5_SAMPLE_WORKER"] = $null
        $envAll["APS5_SAMPLE_COMMITTER"] = $null
    }
    $midCopied = $false
    if ($extraEnv.ContainsKey("APS5_CAPTURE_TRACE")) {
        $tele = Join-Path $dir "videoout"
        New-Item -ItemType Directory -Force -Path $tele | Out-Null
        $envAll["APS5_VIDEOOUT_TELEMETRY_DIR"] = $tele
    }
    $saved = @{}
    foreach ($key in $envAll.Keys) {
        $saved[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
        [Environment]::SetEnvironmentVariable($key, $envAll[$key], "Process")
    }
    $pyArgs = @((Join-Path $MainSrc "tools\title_run.py"), "--games", $GamesDir, "--build", $MainBuild,
        "--out", $dir, "--runs", "1", "--seconds", "$seconds", "--note", "$label", $titleId)
    $line = ($pyArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join " "
    $process = Start-Process -FilePath $script:Python -ArgumentList $line -WorkingDirectory $MainSrc `
        -RedirectStandardOutput (Join-Path $dir "title_run.out.log") -RedirectStandardError (Join-Path $dir "title_run.err.log") `
        -NoNewWindow -PassThru
    $null = $process.Handle
    $peakPrivate = 0L; $lowestFree = [int]::MaxValue; $guard = ""; $tick = 0; $gameSeconds = 0
    $marks = @{}
    while (-not $process.HasExited) {
        Start-Sleep -Seconds 1
        $tick++
        $games = @(Get-Process -Name $titleId -ErrorAction SilentlyContinue)
        $now = 0L
        foreach ($game in $games) {
            try {
                $game.Refresh()
                $now += $game.PrivateMemorySize64
                if ($game.PrivateMemorySize64 -gt $peakPrivate) { $peakPrivate = $game.PrivateMemorySize64 }
            } catch { }
        }
        if ($games.Count -eq 0) { continue }
        $gameSeconds++
        foreach ($mark in @(10, 20, 60, 120, 240)) { if ($gameSeconds -eq $mark) { $marks[$mark] = [int]($now / 1MB) } }
        if ($sampling -and -not $midCopied -and $gameSeconds -ge $SampleFromSeconds) {
            foreach ($name in @("worker", "committer")) {
                foreach ($suffix in @(".txt", ".collapsed.txt")) {
                    $from = Join-Path $samples "$name$suffix"
                    if (Test-Path $from) { Copy-Item $from (Join-Path $samples "$name.mid$suffix") -Force }
                }
            }
            $midCopied = $true
        }
        if (($tick % $ShotEvery) -ne 0) { continue }
        if (-not (Test-Path $trigger)) { New-Item -ItemType File -Path $trigger -Force | Out-Null }
        $free = Get-FreeCommitMiB
        if ($free -ge 0 -and $free -lt $lowestFree) { $lowestFree = $free }
        $privateMiB = [int]($peakPrivate / 1MB)
        if ([string]::IsNullOrEmpty($guard) -and ($privateMiB -gt $PrivateLimitMiB -or ($free -ge 0 -and $free -lt $FreeCommitMiB))) {
            $guard = "memory guard after $gameSeconds s (private $privateMiB MiB, free commit $free MiB)"
            foreach ($game in $games) { try { Stop-Process -Id $game.Id -Force } catch { } }
        }
    }
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key], "Process") }
    $count = @(Get-ChildItem -Path $shots -Filter *.png -ErrorAction SilentlyContinue).Count
    if ($lowestFree -eq [int]::MaxValue) { $lowestFree = -1 }
    $markText = (@(10, 20, 60, 120, 240) | ForEach-Object { if ($marks.ContainsKey($_)) { "$($_)s=$($marks[$_])" } else { "$($_)s=-" } }) -join " "
    return [pscustomobject]@{ Label = $label; Dir = $dir; Shots = $shots; ShotCount = $count; Exit = $process.ExitCode;
        PeakPrivateMiB = [int]($peakPrivate / 1MB); LowestFreeMiB = $lowestFree; Guard = $guard; Marks = $markText;
        Sampling = $sampling; Samples = $samples }
}

function Add-LogLines($run) {
    $files = @(Get-ChildItem -Path $run.Dir -Recurse -File -Include *.log, *.txt, *.jsonl -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -ne "title_run.out.log" -and $_.FullName -notlike "*\samples\*" -and $_.FullName -notlike "*\shots\*" })
    foreach ($name in $Patterns.Keys) {
        $hits = @($files | Select-String -Pattern $Patterns[$name] -ErrorAction SilentlyContinue | Select-Object -First 6)
        $total = @($files | Select-String -Pattern $Patterns[$name] -ErrorAction SilentlyContinue).Count
        if ($total -eq 0) { continue }
        Add-Line "  [$name] $total lines, first ones:"
        foreach ($h in $hits) {
            $text = $h.Line.Trim()
            if ($text.Length -gt 260) { $text = $text.Substring(0, 260) + " ..." }
            Add-Line "    $text"
        }
    }
}

# Keep the results of an earlier run: move its folder and summary aside, never delete them.
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
if (Test-Path $OutDir) {
    $kept = "night-tests-$stamp"
    Rename-Item -Path $OutDir -NewName $kept
    Write-Host "Earlier results kept in: $(Join-Path $OutRoot $kept)" -ForegroundColor Yellow
}
if (Test-Path $SummaryPath) {
    $keptSummary = "night-tests-summary-$stamp.txt"
    Rename-Item -Path $SummaryPath -NewName $keptSummary
    Write-Host "Earlier summary kept as: $(Join-Path $OutRoot $keptSummary)" -ForegroundColor Yellow
}
if (-not (Test-Path $GamesDir)) { Stop-Test "GamesDir not found: $GamesDir" }
$gamesDrive = [System.IO.Path]::GetPathRoot((Resolve-Path $GamesDir).Path)
$outDrive = [System.IO.Path]::GetPathRoot((Resolve-Path $OutRoot).Path)
if ($gamesDrive -ne $outDrive) {
    Write-Host "Stopped: games are on $gamesDrive but -OutRoot is on $outDrive. Every run would copy the whole game there. Leave -OutRoot empty or put it on $gamesDrive." -ForegroundColor Red
    exit 1
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Add-Line "AnyPS5 night tests: $Ref"
Add-Line "Date: $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
Add-Line "God of War $GowTitleId $Seconds s per run, Astro Bot $AstroTitleId $AstroSeconds s per run, $Rounds round(s), a screenshot every $ShotEvery s"
Add-Line "All runs: APS5_DISPATCH_CACHE_BYTES=268435456, memory guard at private $PrivateLimitMiB MiB or free commit $FreeCommitMiB MiB"
try { Add-Line ("PC memory: {0} GB" -f [int]((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)) } catch { }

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
foreach ($id in @($GowTitleId, $AstroTitleId)) {
    if (@(Get-Process -Name $id -ErrorAction SilentlyContinue).Count -gt 0) { Stop-Test "$id is already running; close it first" }
}

# Pick the runs.
$plan = New-Object System.Collections.Generic.List[object]
$knownNames = @($GowVariants.Keys) + @($OptionalGow.Keys) + @($AstroVariants.Keys)
foreach ($name in $Only) { if ($knownNames -notcontains $name) { Stop-Test "unknown run name '$name' (known: $($knownNames -join ', '))" } }
$haveGow = $true
$haveAstro = -not $SkipAstro
foreach ($name in $GowVariants.Keys) { if ($haveGow -and ($Only.Count -eq 0 -or $Only -contains $name)) { $plan.Add(@($GowTitleId, $Seconds, $name, $GowVariants[$name])) } }
foreach ($name in $OptionalGow.Keys) { if ($haveGow -and $Only -contains $name) { $plan.Add(@($GowTitleId, $Seconds, $name, $OptionalGow[$name])) } }
foreach ($name in $AstroVariants.Keys) { if ($haveAstro -and ($Only.Count -eq 0 -or $Only -contains $name)) { $plan.Add(@($AstroTitleId, $AstroSeconds, $name, $AstroVariants[$name])) } }
if ($plan.Count -eq 0) { Stop-Test "nothing to run" }
Add-Line "Runs: $(($plan | ForEach-Object { $_[2] }) -join ', ')"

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

$results = @()
for ($round = 1; $round -le $Rounds; $round++) {
    foreach ($item in $plan) {
        $label = "$($item[2])-$round"
        Write-Host "== Running: $label ($($item[0])) =="
        $run = Run-Game $item[0] $item[1] $label $item[3]
        $results += $run
        $note = if ($run.Guard) { $run.Guard } else { "ran to the end or exited by itself" }
        Add-Line ("{0}: exit {1}, {2} screenshots, peak private {3} MiB, private at {4}, lowest free commit {5} MiB, {6}" -f $label, $run.Exit, $run.ShotCount, $run.PeakPrivateMiB, $run.Marks, $run.LowestFreeMiB, $note)
        Save-Summary
    }
}

# CPU samples of the base run(s): the hottest functions of the queue worker and the draw committer.
foreach ($r in @($results | Where-Object { $_.Sampling })) {
    $libDirs = @(Get-ChildItem -Path $r.Dir -Recurse -File -Include *.prx, *.dll, *.exe -ErrorAction SilentlyContinue | ForEach-Object { $_.DirectoryName } | Sort-Object -Unique)
    $libArgs = @()
    foreach ($d in $libDirs) { $libArgs += @("--libs", $d) }
    foreach ($name in @("worker", "committer")) {
        $file = Join-Path $r.Samples "$name.collapsed.txt"
        $mid = Join-Path $r.Samples "$name.mid.collapsed.txt"
        Add-Line ""
        if (-not (Test-Path $file)) { Add-Line "== $($r.Label) $($name): no CPU sample file was written =="; continue }
        $symArgs = @((Join-Path $MainSrc "tools\symbolize_samples.py"), $file) + $libArgs + @("--demangle", "--top", "40")
        if (Test-Path $mid) { $symArgs += @("--since", $mid); Add-Line "== $($r.Label) $($name): hottest functions from $SampleFromSeconds s to the end ==" }
        else { Add-Line "== $($r.Label) $($name): hottest functions, whole run ==" }
        $previousPreference = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        $output = & $script:Python @symArgs 2>&1 | ForEach-Object { "$_" }
        $ErrorActionPreference = $previousPreference
        foreach ($l in $output) { Add-Line "$l" }
        Save-Summary
    }
}

Restore-Source

foreach ($r in $results) {
    Add-Line ""
    Add-Line "== $($r.Label) =="
    foreach ($l in @(Get-Content (Join-Path $r.Dir "title_run.out.log") -ErrorAction SilentlyContinue | Select-Object -First 30)) { Add-Line "  $l" }
    Add-LogLines $r
    Save-Summary
}

Add-Line ""
Add-Line "== Screenshot folders =="
foreach ($r in $results) { Add-Line "  $($r.Label): $($r.Shots)" }
Add-Line ""
Add-Line "Your notes for each run: lines at Kratos's waist? black dots? stretched triangles? black screen (Astro Bot)? smoother or not?"
foreach ($r in $results) { Add-Line "  $($r.Label): " }
Add-Line "If a run hit the memory guard, note it; after the RAM upgrade run it again with a higher -PrivateLimitMiB."
Add-Line "RESULT: DONE"
Save-Summary
Write-Host ""
Write-Host "Look at the screenshots in: $OutDir" -ForegroundColor Yellow
Write-Host "Send this file: $SummaryPath" -ForegroundColor Yellow
