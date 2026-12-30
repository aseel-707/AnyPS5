param(
    [Parameter(Mandatory = $true)][string]$Src,
    [Parameter(Mandatory = $true)][string]$Build,
    [Parameter(Mandatory = $true)][string]$Agent,
    [string]$Base = "origin/main",
    [string]$Tests = "",
    [switch]$Gpu,
    [switch]$FullTests,
    [int]$Jobs = 12,
    [int]$TestJobs = 8,
    [int]$TestTimeout = 120,
    [int]$WaitMinutes = 30,
    [string]$CacheDir = "C:\ccache\anyps5",
    [string]$CacheSize = "25G",
    [string]$WorkRoot = "C:\workspace"
)

$ErrorActionPreference = "Stop"
$LockFile = Join-Path $WorkRoot "anyps5-build-lock.txt"

function Fail([string]$message, [int]$code) {
    Write-Host "agent-build: $message"
    exit $code
}

if (-not (Test-Path (Join-Path $Src "CMakeLists.txt"))) { Fail "$Src is not an AnyPS5 checkout" 2 }
if ($Gpu -and -not $Tests) { Fail "-Gpu needs -Tests with the focused test pattern" 2 }

$mutex = [System.Threading.Mutex]::new($false, "Global\AnyPS5AgentBuild")
$owned = $false
try {
    try {
        $owned = $mutex.WaitOne([TimeSpan]::FromMinutes($WaitMinutes))
    } catch [System.Threading.AbandonedMutexException] {
        $owned = $true
    }
    if (-not $owned) {
        $holder = if (Test-Path $LockFile) { Get-Content $LockFile -Raw } else { "unknown" }
        Fail "the PC is busy ($holder). Do not wait longer: push the branch and let GitHub CI test it." 3
    }
    "$Agent since $(Get-Date -Format 'yyyy-MM-dd HH:mm') on $Src" | Set-Content $LockFile

    $env:CCACHE_DIR = $CacheDir
    $env:CCACHE_BASEDIR = $WorkRoot
    $env:CCACHE_NOHASHDIR = "1"
    $ccache = Get-Command ccache -ErrorAction SilentlyContinue
    if ($ccache) { & ccache --max-size $CacheSize | Out-Null }
    else { Write-Host "agent-build: ccache not found on PATH; building without the shared cache" }

    if (-not (Test-Path (Join-Path $Build "CMakeCache.txt"))) {
        $configure = @("-G", "Ninja", "-S", $Src, "-B", $Build, "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON")
        if ($ccache) { $configure += @("-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache") }
        & cmake @configure
        if ($LASTEXITCODE -ne 0) { Fail "configure failed" 1 }
    }

    Push-Location $Src
    try {
        & git fetch --quiet origin
        $changed = Join-Path $Build "changed.txt"
        & git diff --name-only -z "--output=$changed" "$Base...HEAD"
        if ($LASTEXITCODE -ne 0) { Fail "git diff against $Base failed" 1 }
        $graph = Join-Path $Build "test-graph.json"
        $selectTool = Join-Path $Src "tools\select_tests.py"

        if ($Tests) {
            $targets = & python $selectTool targets $Build $Tests
            if ($LASTEXITCODE -ne 0) { Fail "no tests match $Tests" 1 }
            & cmake --build $Build --parallel $Jobs --target libs @targets
            if ($LASTEXITCODE -ne 0) { Fail "build failed" 1 }
        } else {
            if (Test-Path $graph) {
                & python $selectTool select $Build $graph $changed
                if ($LASTEXITCODE -ne 0) { Fail "test selection failed" 1 }
            }
            $selectNinja = Join-Path $Build "select.ninja"
            if (Test-Path $selectNinja) {
                & ninja -C $Build -j $Jobs -f select.ninja selected
            } else {
                & cmake --build $Build --parallel $Jobs
            }
            if ($LASTEXITCODE -ne 0) { Fail "build failed" 1 }
            if (-not (Test-Path $selectNinja)) {
                & python $selectTool dump $Build $graph
            }
        }

        $ctestArgs = @("--output-on-failure", "--timeout", "$TestTimeout", "--no-tests=error",
            "--output-junit", (Join-Path $Build "agent-ctest.xml"))
        if ($Gpu) {
            $env:ANYPS5_REQUIRE_VULKAN = "1"
            $env:ANYPS5_NO_SHADER_CACHE = "1"
            $env:VK_INSTANCE_LAYERS = "VK_LAYER_KHRONOS_validation"
            $env:VK_LOADER_DEBUG = "layer"
            & ctest --test-dir $Build -R $Tests -V @ctestArgs
        } elseif ($Tests) {
            & ctest --test-dir $Build -R $Tests --parallel $TestJobs @ctestArgs
        } elseif ($FullTests) {
            & ctest --test-dir $Build --parallel $TestJobs @ctestArgs
        } elseif (Test-Path (Join-Path $Build "select.tests")) {
            & python $selectTool ctest $Build --parallel $TestJobs @ctestArgs
        } else {
            Write-Host "agent-build: the change selects the full test run. Leave it to GitHub CI, or pass -FullTests."
            $global:LASTEXITCODE = 0
        }
        if ($LASTEXITCODE -ne 0) { Fail "tests failed (see $Build\agent-ctest.xml)" 1 }
        if ($ccache) { & ccache --show-stats }
        Write-Host "agent-build: done"
    } finally {
        Pop-Location
    }
} finally {
    if ($owned) {
        Remove-Item $LockFile -ErrorAction SilentlyContinue
        $mutex.ReleaseMutex()
    }
    $mutex.Dispose()
}
