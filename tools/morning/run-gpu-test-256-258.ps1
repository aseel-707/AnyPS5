param(
    [string]$Root = (Get-Location).Path,
    [string]$MainSha = "1ca5651a5d0625b07f1a415466d9f0ec1a8855ef",
    [string]$PrNumber = "256-258",
    [string]$PrSha = "735ade0937cc5fe9bfe69ca2b582c05a5432d691",
    [string]$PrRef = "claude/gow-fixes-combined-10",
    [string]$Includes = "PRs 256, 257, 258 and 261 to 284 without 276 (mesh wave LDS order, mesh ended waves, mesh all-zero position clip, vertex fetch draw offset guards, digest alias memo, dispatch cache pending units, layered mip write ranges, storage images before completion labels, sparse decommitted piece, dispatch-cache relocation, null descriptor fields, pending unit scans, Windows write walk retry, whole-window buffers, result memo count, array layer refresh proof, recompiler pass speedups, 2 GiB buffer stores, draw space reuse flush, SurfaceKey pitch, buffer store DST_SEL, expanded HTILE depth, wireframe depth bias, table image cube limit, SIMD index range, shadow BDA overlay cache)",
    [string]$TestPattern = "^(agc|shader_stutter|video_out)",
    [int]$Jobs = 4,
    [int]$TestTimeout = 300,
    [string]$Config = "Release",
    [string]$MinLayerVersion = "1.4.335",
    [string]$RepoUrl = "https://github.com/aseel-707/AnyPS5.git"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2

$MainSrc = Join-Path $Root "main-src"
$MainBuild = Join-Path $Root "build-main"
$PrSrc = Join-Path $Root "pr-src"
$PrBuild = Join-Path $Root "build-pr"
$LogDir = Join-Path $Root "gpu-test-$PrNumber"
$SummaryPath = Join-Path $Root "gpu-summary-$PrNumber.txt"
$Summary = New-Object System.Collections.Generic.List[string]

function Add-Line([string]$text) {
    $Summary.Add($text)
    Write-Host $text
}

function Save-Summary {
    Set-Content -Path $SummaryPath -Value $Summary -Encoding UTF8
}

function Stop-Test([string]$reason) {
    Add-Line ""
    Add-Line "RESULT: STOPPED - $reason"
    Save-Summary
    Write-Host ""
    Write-Host "Stopped: $reason" -ForegroundColor Red
    Write-Host "Send this file: $SummaryPath" -ForegroundColor Yellow
    exit 1
}

function Invoke-Git([string]$repo, [string[]]$GitArgs) {
    & git -C $repo @GitArgs
    if ($LASTEXITCODE -ne 0) { Stop-Test "git $($GitArgs -join ' ') failed in $repo" }
}

function Read-Cache([string]$build) {
    $cache = @{}
    $file = Join-Path $build "CMakeCache.txt"
    if (-not (Test-Path $file)) { return $cache }
    foreach ($line in Get-Content $file) {
        if ($line -match '^([A-Za-z0-9_.+-]+):([A-Z]+)=(.*)$') {
            $cache[$Matches[1]] = @{ Type = $Matches[2]; Value = $Matches[3] }
        }
    }
    return $cache
}

function Get-CacheValue($cache, [string]$name) {
    if ($cache.ContainsKey($name)) { return $cache[$name].Value }
    return ""
}

function Quote-Arg([string]$value) {
    if ($value -match '[\s"]') { return '"' + ($value -replace '"', '\"') + '"' }
    return $value
}

function Start-Ctest([string]$build, [string[]]$CtestArgs, [string]$name) {
    $allArgs = @("--test-dir", $build) + $CtestArgs
    if ($script:MultiConfig) { $allArgs += @("-C", $Config) }
    $line = ($allArgs | ForEach-Object { Quote-Arg $_ }) -join " "
    $out = Join-Path $LogDir "$name.log"
    $err = Join-Path $LogDir "$name.err.log"
    $process = Start-Process -FilePath $script:Ctest -ArgumentList $line -RedirectStandardOutput $out -RedirectStandardError $err -NoNewWindow -PassThru
    $null = $process.Handle
    return $process
}

function Invoke-Ctest([string]$build, [string[]]$CtestArgs, [string]$name) {
    $process = Start-Ctest $build $CtestArgs $name
    $process.WaitForExit()
}

function Get-Results([string[]]$logs) {
    $results = [ordered]@{}
    foreach ($log in $logs) {
        if (-not (Test-Path $log)) { continue }
        foreach ($hit in (Select-String -Path $log -Pattern '^\s*\d+/\d+\s+Test\s+#\d+:')) {
            $line = $hit.Line
            if ($line -match '^\s*\d+/\d+\s+Test\s+#\d+:\s+(.+?)\s*\.{2,}\s*(\**)\s*(.+?)\s*(\d+\.\d+ sec)?\s*$') {
                $testName = $Matches[1]
                $status = $Matches[3]
                if ($status -match '^Passed') { $state = "passed" }
                elseif ($status -match '^Skipped') { $state = "skipped" }
                else { $state = "failed" }
                $results[$testName] = $state
            }
        }
    }
    return $results
}

function Get-Vuids([string[]]$logs) {
    $counts = @{}
    $existing = @($logs | Where-Object { Test-Path $_ })
    if ($existing.Count -eq 0) { return $counts }
    foreach ($match in (Select-String -Path $existing -Pattern 'VUID-[A-Za-z0-9_-]+' -AllMatches)) {
        foreach ($m in $match.Matches) {
            if ($counts.ContainsKey($m.Value)) { $counts[$m.Value]++ } else { $counts[$m.Value] = 1 }
        }
    }
    return $counts
}

function Format-Vuids($counts) {
    if ($counts.Count -eq 0) { return @("  none") }
    return @($counts.GetEnumerator() | Sort-Object -Property Value -Descending | ForEach-Object { "  $($_.Value)  $($_.Key)" })
}

function Get-TestNames([string]$build) {
    $listArgs = @("--test-dir", $build, "-N", "-R", $TestPattern)
    if ($script:MultiConfig) { $listArgs += @("-C", $Config) }
    $names = @()
    foreach ($line in (& $script:Ctest @listArgs)) {
        if ($line -match '^\s*Test\s+#\d+:\s+(\S+)') { $names += $Matches[1] }
    }
    return $names
}

function Build-Tree([string]$build, [string]$label) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    $mode = ""
    $generator = Get-CacheValue (Read-Cache $build) "CMAKE_GENERATOR"
    $ninja = Get-CacheValue (Read-Cache $build) "CMAKE_MAKE_PROGRAM"
    $selectedOk = $false
    if ($generator -eq "Ninja" -and $ninja) {
        $root = (Resolve-Path $build).Path.Replace('\', '/').TrimEnd('/') + '/'
        try {
            $json = & $script:Ctest --test-dir $build --show-only=json-v1 -R $TestPattern | Out-String | ConvertFrom-Json
        } catch {
            $json = [pscustomobject]@{ tests = @() }
        }
        $outs = @($json.tests | Where-Object { $_.PSObject.Properties.Name -contains "command" } | ForEach-Object { $_.command } |
            ForEach-Object { ($_ -replace '^-D[A-Z_]+=', '').Replace('\', '/') } |
            Where-Object { $_.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) -and $_ -match '\.(exe|prx|dll)$' } |
            ForEach-Object { $_.Substring($root.Length) } | Sort-Object -Unique)
        if ($outs.Count -gt 0) {
            $selectedOk = $true
            for ($i = 0; $i -lt $outs.Count; $i += 100) {
                $chunk = $outs[$i..([Math]::Min($i + 99, $outs.Count - 1))]
                & $ninja -C $build @chunk | Out-Host
                if ($LASTEXITCODE -ne 0) { $selectedOk = $false; break }
            }
            if ($selectedOk) { $mode = "selected targets ($($outs.Count))" }
        }
    }
    if (-not $selectedOk) {
        $buildArgs = @("--build", $build, "--parallel")
        if ($script:MultiConfig) { $buildArgs += @("--config", $Config) }
        & $script:Cmake @buildArgs | Out-Host
        if ($LASTEXITCODE -ne 0) {
            $watch.Stop()
            Stop-Test "$label build failed (see the build output above)"
        }
        $mode = "full build"
    }
    $watch.Stop()
    return "$label built by $mode in $([int]$watch.Elapsed.TotalMinutes) min"
}

function Test-Layer([string]$build, [string]$label) {
    $env:VK_LOADER_DEBUG = "layer"
    Invoke-Ctest $build @("-R", "^agc_driver_image_table$", "-V") "$label-layer"
    Remove-Item Env:VK_LOADER_DEBUG
    $logs = @((Join-Path $LogDir "$label-layer.log"), (Join-Path $LogDir "$label-layer.err.log"))
    $inserted = Select-String -Path $logs -SimpleMatch 'Insert instance layer "VK_LAYER_KHRONOS_validation"' -Quiet
    $missing = Select-String -Path $logs -SimpleMatch 'was not found but was requested by env var VK_INSTANCE_LAYERS' -Quiet
    if (-not $inserted -or $missing) { return $false }
    return $true
}

if (-not (Test-Path (Join-Path $MainSrc ".git"))) {
    Write-Host "main-src was not found in $Root. Open PowerShell in the folder that holds main-src and build-main, or pass -Root <folder>." -ForegroundColor Red
    exit 1
}
if (-not (Test-Path (Join-Path $MainBuild "CMakeCache.txt"))) {
    Write-Host "build-main\CMakeCache.txt was not found in $Root." -ForegroundColor Red
    exit 1
}
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$total = [System.Diagnostics.Stopwatch]::StartNew()

Add-Line "AnyPS5 desktop GPU test for PR $PrNumber"
Add-Line "Tested tree: $PrRef = $Includes"
Add-Line "Date: $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
Add-Line "Folder: $Root"

$mainCache = Read-Cache $MainBuild
$script:Cmake = Get-CacheValue $mainCache "CMAKE_COMMAND"
if (-not $script:Cmake -or -not (Test-Path $script:Cmake)) { $script:Cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not $script:Cmake) { Stop-Test "cmake was not found" }
$script:Ctest = Join-Path (Split-Path $script:Cmake) "ctest.exe"
if (-not (Test-Path $script:Ctest)) { $script:Ctest = (Get-Command ctest -ErrorAction SilentlyContinue).Source }
if (-not $script:Ctest) { Stop-Test "ctest was not found" }
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Stop-Test "git was not found" }
$script:MultiConfig = $mainCache.ContainsKey("CMAKE_CONFIGURATION_TYPES")
foreach ($tool in @((Get-CacheValue $mainCache "CMAKE_CXX_COMPILER"), (Get-CacheValue $mainCache "CMAKE_MAKE_PROGRAM"))) {
    if ($tool -and (Test-Path $tool)) {
        $dir = (Split-Path $tool).Replace('/', '\')
        if (($env:PATH -split ';') -notcontains $dir) { $env:PATH = "$dir;$env:PATH" }
    }
}

Write-Host "== Checking out main =="
if (& git -C $MainSrc status --porcelain --untracked-files=no --ignore-submodules) { Stop-Test "main-src has local changes; commit or stash them first" }
Invoke-Git $MainSrc @("fetch", "origin", "main")
$remoteMain = (& git -C $MainSrc rev-parse FETCH_HEAD).Trim()
if ($remoteMain -ne $MainSha) { Stop-Test "main on GitHub is now $remoteMain, expected $MainSha (the test file needs new SHAs)" }
Invoke-Git $MainSrc @("checkout", "--detach", $MainSha)
Invoke-Git $MainSrc @("submodule", "update", "--init", "--recursive")
$builtMain = (& git -C $MainSrc rev-parse HEAD).Trim()
if ($builtMain -ne $MainSha) { Stop-Test "main-src is at $builtMain, expected $MainSha" }

Write-Host "== Checking out PR $PrNumber =="
if (-not (Test-Path (Join-Path $PrSrc ".git"))) {
    & git clone $RepoUrl $PrSrc
    if ($LASTEXITCODE -ne 0) { Stop-Test "git clone of $RepoUrl failed" }
}
if (& git -C $PrSrc status --porcelain --untracked-files=no --ignore-submodules) { Stop-Test "pr-src has local changes; commit or stash them first" }
Invoke-Git $PrSrc @("fetch", "origin", $PrRef)
$remotePr = (& git -C $PrSrc rev-parse FETCH_HEAD).Trim()
if ($remotePr -ne $PrSha) { Stop-Test "PR $PrNumber head on GitHub is now $remotePr, expected $PrSha (the test file needs new SHAs)" }
Invoke-Git $PrSrc @("checkout", "--detach", $PrSha)
Invoke-Git $PrSrc @("submodule", "update", "--init", "--recursive")
$builtPr = (& git -C $PrSrc rev-parse HEAD).Trim()
if ($builtPr -ne $PrSha) { Stop-Test "pr-src is at $builtPr, expected $PrSha" }
Add-Line "Built SHAs: main $builtMain, PR $PrNumber $builtPr"

Write-Host "== Configuring =="
& $script:Cmake -S $MainSrc -B $MainBuild
if ($LASTEXITCODE -ne 0) { Stop-Test "configure of build-main failed" }
if (Test-Path (Join-Path $PrBuild "CMakeCache.txt")) {
    & $script:Cmake -S $PrSrc -B $PrBuild
} else {
    $configure = @("-S", $PrSrc, "-B", $PrBuild, "-G", (Get-CacheValue $mainCache "CMAKE_GENERATOR"))
    $copied = @("CMAKE_BUILD_TYPE", "CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_MAKE_PROGRAM", "CMAKE_C_COMPILER_LAUNCHER", "CMAKE_CXX_COMPILER_LAUNCHER", "BUILD_TESTING")
    foreach ($name in $mainCache.Keys) {
        if ($name -match '^(ANYPS5_|APS5_)' -and $mainCache[$name].Type -ne "INTERNAL" -and $mainCache[$name].Type -ne "STATIC") { $copied += $name }
    }
    foreach ($name in ($copied | Sort-Object -Unique)) {
        $value = Get-CacheValue $mainCache $name
        if ($value -ne "") { $configure += "-D$name=$value" }
    }
    & $script:Cmake @configure
}
if ($LASTEXITCODE -ne 0) { Stop-Test "configure of build-pr failed" }

Write-Host "== Building =="
Add-Line (Build-Tree $MainBuild "main")
Add-Line (Build-Tree $PrBuild "PR $PrNumber")

Write-Host "== Vulkan =="
$env:ANYPS5_REQUIRE_VULKAN = "1"
$env:ANYPS5_NO_SHADER_CACHE = "1"
$env:VK_INSTANCE_LAYERS = "VK_LAYER_KHRONOS_validation"
$gpuName = "unknown"
$driver = "unknown"
$layerVersion = "unknown"
if (Get-Command vulkaninfo -ErrorAction SilentlyContinue) {
    $info = & vulkaninfo --summary | Out-String
    if ($info -match 'deviceName\s*=\s*(.+)') { $gpuName = $Matches[1].Trim() }
    if ($info -match 'driverVersion\s*=\s*(.+)') { $driver = $Matches[1].Trim() }
    if ($info -match 'VK_LAYER_KHRONOS_validation[^\r\n]*?(\d+\.\d+\.\d+)') { $layerVersion = $Matches[1] }
}
Add-Line "GPU: $gpuName"
Add-Line "Driver: $driver"
Add-Line "Validation layer: $layerVersion"
if ($layerVersion -ne "unknown" -and ([version]$layerVersion -lt [version]$MinLayerVersion)) {
    Stop-Test "validation layer $layerVersion is older than $MinLayerVersion; update the Vulkan SDK"
}

$mainLayer = Test-Layer $MainBuild "main"
$prLayer = Test-Layer $PrBuild "pr$PrNumber"
Add-Line "Layer check: main $(if ($mainLayer) { 'OK' } else { 'FAILED' }), PR $PrNumber $(if ($prLayer) { 'OK' } else { 'FAILED' })"
if (-not $mainLayer -or -not $prLayer) { Stop-Test "the validation layer was not loaded; logs in $LogDir" }

Write-Host "== Running main and PR $PrNumber in parallel (this takes a while) =="
$runArgs = @("-R", $TestPattern, "-j", "$Jobs", "-V", "--timeout", "$TestTimeout")
$runWatch = [System.Diagnostics.Stopwatch]::StartNew()
$mainRun = Start-Ctest $MainBuild $runArgs "main-gfx"
$prRun = Start-Ctest $PrBuild $runArgs "pr$PrNumber-gfx"
$mainRun.WaitForExit()
$mainMinutes = [int]$runWatch.Elapsed.TotalMinutes
$prRun.WaitForExit()
$prMinutes = [int]$runWatch.Elapsed.TotalMinutes
Add-Line "Full runs: main $mainMinutes min, PR $PrNumber $prMinutes min (-j $Jobs, in parallel)"

$mainFull = Get-Results @((Join-Path $LogDir "main-gfx.log"))
$prFull = Get-Results @((Join-Path $LogDir "pr$PrNumber-gfx.log"))
if ($mainFull.Count -eq 0 -or $prFull.Count -eq 0) { Stop-Test "no test results were found in the run logs; logs in $LogDir" }

Write-Host "== Rerunning failures once, one at a time =="
$mainRerun = [ordered]@{}
$prRerun = [ordered]@{}
$rerunArgs = @("--rerun-failed", "-j", "1", "-V", "--timeout", "$TestTimeout")
if (@($mainFull.Values | Where-Object { $_ -eq "failed" }).Count -gt 0) {
    Invoke-Ctest $MainBuild $rerunArgs "main-rerun"
    $mainRerun = Get-Results @((Join-Path $LogDir "main-rerun.log"))
}
if (@($prFull.Values | Where-Object { $_ -eq "failed" }).Count -gt 0) {
    Invoke-Ctest $PrBuild $rerunArgs "pr$PrNumber-rerun"
    $prRerun = Get-Results @((Join-Path $LogDir "pr$PrNumber-rerun.log"))
}

function Get-Final($full, $rerun) {
    $final = [ordered]@{}
    foreach ($name in $full.Keys) {
        if ($full[$name] -eq "failed" -and $rerun.Contains($name)) { $final[$name] = $rerun[$name] } else { $final[$name] = $full[$name] }
    }
    return $final
}
$mainFinal = Get-Final $mainFull $mainRerun
$prFinal = Get-Final $prFull $prRerun

function Add-RunReport([string]$label, $full, $final) {
    $passed = @($final.Keys | Where-Object { $final[$_] -eq "passed" })
    $failed = @($final.Keys | Where-Object { $final[$_] -eq "failed" })
    $skipped = @($final.Keys | Where-Object { $final[$_] -eq "skipped" })
    $flaky = @($full.Keys | Where-Object { $full[$_] -eq "failed" -and $final[$_] -eq "passed" })
    Add-Line ""
    Add-Line "[$label] passed $($passed.Count), failed $($failed.Count), skipped $($skipped.Count)"
    Add-Line "  failed (also failed on rerun): $(if ($failed.Count) { $failed -join ', ' } else { 'none' })"
    Add-Line "  flaky (passed only on rerun): $(if ($flaky.Count) { $flaky -join ', ' } else { 'none' })"
}
Add-RunReport "main" $mainFull $mainFinal
Add-RunReport "PR $PrNumber" $prFull $prFinal

$mainNames = Get-TestNames $MainBuild
$prNames = Get-TestNames $PrBuild
$newTests = @($prNames | Where-Object { $mainNames -notcontains $_ })
$newProblems = @()
foreach ($name in $newTests) {
    if (-not $prFinal.Contains($name)) { $newProblems += "$name (did not run)" }
    elseif ($prFinal[$name] -ne "passed") { $newProblems += "$name ($($prFinal[$name]))" }
}
Add-Line ""
Add-Line "Tests only on PR ${PrNumber}: $($newTests.Count); not passing: $(if ($newProblems.Count) { $newProblems -join ', ' } else { 'none' })"

$regressions = @($prFinal.Keys | Where-Object { $prFinal[$_] -eq "failed" -and $mainFinal.Contains($_) -and $mainFinal[$_] -eq "passed" })
$bothFail = @($prFinal.Keys | Where-Object { $prFinal[$_] -eq "failed" -and $mainFinal.Contains($_) -and $mainFinal[$_] -eq "failed" })
Add-Line "Pass on main but fail on PR ${PrNumber}: $(if ($regressions.Count) { $regressions -join ', ' } else { 'none' })"
Add-Line "Fail on both (known: agc_driver_guest_memory_lifetime_heap and _uncached): $(if ($bothFail.Count) { $bothFail -join ', ' } else { 'none' })"

$mainLogs = @("main-gfx.log", "main-gfx.err.log", "main-rerun.log", "main-rerun.err.log") | ForEach-Object { Join-Path $LogDir $_ }
$prLogs = @("pr$PrNumber-gfx.log", "pr$PrNumber-gfx.err.log", "pr$PrNumber-rerun.log", "pr$PrNumber-rerun.err.log") | ForEach-Object { Join-Path $LogDir $_ }
$mainVuids = Get-Vuids $mainLogs
$prVuids = Get-Vuids $prLogs
$newVuids = @($prVuids.Keys | Where-Object { -not $mainVuids.ContainsKey($_) } | Sort-Object)
Add-Line ""
Add-Line "VUIDs on main (count, id):"
foreach ($line in (Format-Vuids $mainVuids)) { Add-Line $line }
Add-Line "VUIDs on PR $PrNumber (count, id):"
foreach ($line in (Format-Vuids $prVuids)) { Add-Line $line }
Add-Line "VUIDs on PR $PrNumber that are not on main: $(if ($newVuids.Count) { $newVuids -join ', ' } else { 'none' })"

$total.Stop()
Add-Line ""
Add-Line "Total time: $([int]$total.Elapsed.TotalMinutes) min"
if ($newVuids.Count -eq 0 -and $regressions.Count -eq 0 -and $newProblems.Count -eq 0) {
    Add-Line "RESULT: OK - no new VUIDs, no new failures, all new tests passed"
} else {
    Add-Line "RESULT: NEEDS REVIEW - see the lists above"
}
Save-Summary
Write-Host ""
Write-Host "Done. Send this file: $SummaryPath" -ForegroundColor Green
Write-Host "Full logs are in $LogDir"
