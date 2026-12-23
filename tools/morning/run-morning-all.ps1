# Runs the night's five AnyPS5 test scripts one after another, so you start them once.
# Run it yourself in PowerShell on your desktop, from the folder that holds main-src, build-main and these scripts:
#   powershell -ExecutionPolicy Bypass -File run-morning-all.ps1 -GamesDir "D:\path\to\folder\with\extracted\game"
# Each script builds its own branch, puts main-src back, and writes its own summary file. If one stops, the next
# one still runs. At the end this lists the summary files to send back. It takes a few hours in total.
# -Only takes a comma-separated subset, for example -Only "picture,cpu".
param(
    [Parameter(Mandatory = $true)][string]$GamesDir,
    [string]$Root = (Get-Location).Path,
    [string]$Only = "gpu,picture,cpu,stall,memory"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version 2

$steps = [ordered]@{
    "gpu" = @{ Script = "run-gpu-test-256-258.ps1"; Summary = "gpu-summary-256-258.txt"; Games = $false };
    "picture" = @{ Script = "run-gow-picture-256-258.ps1"; Summary = "gow-picture-summary.txt"; Games = $true };
    "cpu" = @{ Script = "run-gow-cpu-samples.ps1"; Summary = "gow-cpu-samples-summary.txt"; Games = $true };
    "stall" = @{ Script = "run-gow-cold-stall-259.ps1"; Summary = "gow-cold-stall-summary.txt"; Games = $true };
    "memory" = @{ Script = "run-gow-memory-260.ps1"; Summary = "gow-memory-260-summary.txt"; Games = $true }
}
$wanted = @($Only.Split(",") | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$results = @()
foreach ($name in $steps.Keys) {
    if ($wanted -notcontains $name) { continue }
    $step = $steps[$name]
    $script = Join-Path $here $step.Script
    if (-not (Test-Path $script)) { $results += "${name}: script not found ($($step.Script))"; continue }
    Write-Host ""
    Write-Host "===== $name : $($step.Script) =====" -ForegroundColor Cyan
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    $arguments = @("-ExecutionPolicy", "Bypass", "-File", $script, "-Root", $Root)
    if ($step.Games) { $arguments += @("-GamesDir", $GamesDir) }
    & powershell @arguments
    $code = $LASTEXITCODE
    $watch.Stop()
    $summary = Join-Path $Root $step.Summary
    $state = if (Test-Path $summary) { (Get-Content $summary -ErrorAction SilentlyContinue | Where-Object { $_ -like "RESULT:*" } | Select-Object -Last 1) } else { "no summary file" }
    if (-not $state) { $state = "no RESULT line" }
    $results += ("{0}: exit {1}, {2} min, {3}, file {4}" -f $name, $code, [int]$watch.Elapsed.TotalMinutes, $state, $summary)
}
Write-Host ""
Write-Host "===== Done =====" -ForegroundColor Yellow
foreach ($line in $results) { Write-Host $line }
Write-Host "Send the summary files listed above." -ForegroundColor Yellow
