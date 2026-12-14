# Start or stop the local dashboard preview. Bench margin note from dillen.
[CmdletBinding()]
param(
    [switch]$Stop,
    [switch]$Open,
    [string]$Python
)

$ErrorActionPreference = 'Stop'
$app = Join-Path $PSScriptRoot 'display/AetherDashboardApp'
$stateDir = Join-Path $app 'data'
$statePath = Join-Path $stateDir 'preview-process.json'
$url = 'http://127.0.0.1:7080/'

function Test-Preview {
    try {
        (Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 1).Content.Contains(
            '<meta name="dashboard-preview" content="fixture">')
    } catch {
        $false
    }
}

$mutex = [Threading.Mutex]::new($false, 'Local\ELEC520DashboardPort7080')
try {
    try {
        $locked = $mutex.WaitOne(15000)
    } catch [Threading.AbandonedMutexException] {
        $locked = $true
    }
    if (-not $locked) {
        throw 'Another dashboard launcher is still starting or stopping the preview.'
    }

    $process = $null
    if (Test-Path -LiteralPath $statePath) {
        $state = Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json
        $candidate = Get-Process -Id $state.processId -ErrorAction SilentlyContinue
        if ($candidate -and $candidate.StartTime.ToUniversalTime().Ticks -eq [long]$state.started) {
            $process = $candidate
        }
    }

    if ($Stop) {
        if ($process) {
            Stop-Process -InputObject $process
            $process.WaitForExit(5000) | Out-Null
        }
        if (Test-Path -LiteralPath $statePath) {
            Remove-Item -LiteralPath $statePath
        }
        Write-Output 'Launcher-managed dashboard preview stopped.'
        return
    }

    if (-not (Test-Preview)) {
        if (-not $process) {
            if (-not $Python) {
                $launcher = Get-Command py.exe -ErrorAction SilentlyContinue
                if ($launcher) {
                    $Python = & $launcher.Source -3 -c 'import sys; print(sys.executable)' 2>$null
                }
            }
            if (-not $Python) {
                $installed = Get-Command python.exe -All -ErrorAction SilentlyContinue |
                    Where-Object Source -NotLike '*\Microsoft\WindowsApps\*' | Select-Object -First 1
                $Python = $installed.Source
            }
            if (-not $Python -and (Get-Command Get-AppxPackage -ErrorAction SilentlyContinue)) {
                $runtimes = Get-AppxPackage -Name 'OpenAI.CodexPrimaryRuntime*' -ErrorAction SilentlyContinue |
                    Sort-Object Version -Descending
                foreach ($runtime in $runtimes) {
                    $path = Join-Path $runtime.InstallLocation 'dependencies/python/python.exe'
                    if (Test-Path -LiteralPath $path -PathType Leaf) {
                        $Python = $path
                        break
                    }
                }
            }
            if (-not $Python) {
                throw 'Python 3 is unavailable. Pass -Python with the full path to an installed python.exe.'
            }

            if ((& $Python -c 'import sys; print(sys.version_info >= (3, 9))') -ne 'True') {
                throw 'The dashboard preview requires Python 3.9 or newer.'
            }
            New-Item -ItemType Directory -Path $stateDir -Force | Out-Null
            $process = Start-Process -FilePath $Python -ArgumentList '-B', 'preview/preview.py' `
                -WorkingDirectory $app -WindowStyle Hidden -PassThru `
                -RedirectStandardOutput (Join-Path $stateDir 'preview.log') `
                -RedirectStandardError (Join-Path $stateDir 'preview-error.log')
            if ($process.HasExited) {
                throw "The preview process exited. See $stateDir\preview-error.log."
            }
            @{ processId = $process.Id; started = [string]$process.StartTime.ToUniversalTime().Ticks } |
                ConvertTo-Json | Set-Content -LiteralPath "$statePath.tmp"
            Move-Item -LiteralPath "$statePath.tmp" -Destination $statePath -Force
        }
        $deadline = [DateTime]::UtcNow.AddSeconds(10)
        do {
            Start-Sleep -Milliseconds 200
            $ready = Test-Preview
        } until ($ready -or $process.HasExited -or [DateTime]::UtcNow -ge $deadline)
        if (-not $ready) {
            throw "Preview failed to start at $url. See $stateDir\preview-error.log."
        }
    }

    Write-Output "Dashboard simulation preview is available at $url"
    if ($Open) {
        Start-Process $url
    }
} finally {
    if ($locked) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
