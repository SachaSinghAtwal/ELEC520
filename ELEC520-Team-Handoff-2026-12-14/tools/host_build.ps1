# Compile and run one host regression with its requested sources. Bench margin note from Jamie.
# Host build + run helper for the C++ tests (Windows + Zig 0.13.0 bundled clang + CNG/BCrypt back end).
param(
    [Parameter(Mandatory = $true)][string]$Test,
    [string[]]$Extra = @(),
    [string]$OutDir = "build-host",
    [string]$ZigCache = ""
)
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
$zig = if ($env:ZIG_EXE) { $env:ZIG_EXE } else { (Get-Command zig -ErrorAction Stop).Source }
if (-not $ZigCache) { $ZigCache = Join-Path $root "$OutDir\zigcache" }
New-Item -ItemType Directory -Force $ZigCache | Out-Null
New-Item -ItemType Directory -Force (Join-Path $ZigCache "local") | Out-Null
$env:ZIG_GLOBAL_CACHE_DIR = $ZigCache
$env:ZIG_LOCAL_CACHE_DIR = Join-Path $ZigCache "local"
New-Item -ItemType Directory -Force (Join-Path $root $OutDir) | Out-Null
$name = [IO.Path]::GetFileNameWithoutExtension($Test)
$exe = Join-Path $root "$OutDir\$name.exe"
$incDirs = @(
    "COMMS\components\common\include",
    "COMMS\components\hal\include",
    "COMMS\components\protocol\include",
    "COMMS\components\transport\include",
    "COMMS\components\router\include",
    "COMMS\components\lora\include",
    "COMMS\components\security_policy\include",
    "COMMS\components\serial_link\include",
    "components\security\include",
    "components\commands\include",
    "components\journal\include",
    "components\discovery\include",
    "tests\unit"
)
$ccArgs = @("c++", "-std=c++17", "-Wall", "-Wextra", "-fno-exceptions", "-fno-rtti", "-DHOME_SECURITY_USE_BCRYPT")
foreach ($d in $incDirs) {
    $ccArgs += "-I"
    $ccArgs += (Join-Path $root $d)
}
$ccArgs += (Join-Path $root $Test)
foreach ($item in $Extra) {
    foreach ($e in ($item -split ',')) {
        $trimmed = $e.Trim()
        if ($trimmed) { $ccArgs += (Join-Path $root $trimmed) }
    }
}
$ccArgs += @("-lbcrypt", "-o", $exe)

& $zig @ccArgs 2>&1 | ForEach-Object {
    $line = $_.ToString()
    if ($line -notmatch "libunwind|dllexport|previous declaration|^_Unwind_|_LIBUNWIND_EXPORT|^\s*\d+\s*\||^\s*\|") {
        Write-Output $line
    }
}
if ($LASTEXITCODE -ne 0) {
    Write-Error "Compilation failed for $Test (exit code $LASTEXITCODE)"
    exit $LASTEXITCODE
}
& $exe
exit $LASTEXITCODE
