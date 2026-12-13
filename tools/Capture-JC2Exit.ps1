param(
    [string]$ProcDump,
    [switch]$AcceptEula
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
if (!$ProcDump) {
    $cachedProcDump = Join-Path $project 'build\tools\ProcDump\procdump.exe'
    if (Test-Path -LiteralPath $cachedProcDump) {
        $ProcDump = $cachedProcDump
    } else {
        $ProcDump = (Get-Command procdump.exe -CommandType Application -ErrorAction Stop).Source
    }
}

$game = @(Get-Process -Name JustCause2 -ErrorAction SilentlyContinue)
if ($game.Count -ne 1 -or !$game[0].Path) {
    throw 'Open one copy of Just Cause 2 to the main menu before starting the capture.'
}

$gameFolder = Split-Path -Parent $game[0].Path
$capture = Join-Path $project ('build\captures\' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $capture | Out-Null
Write-Host "Capture folder: $capture"
Write-Host 'Load the save after ProcDump reports that it is monitoring JustCause2.exe.'

$start = [System.Diagnostics.ProcessStartInfo]::new($ProcDump)
$start.UseShellExecute = $false
$start.RedirectStandardOutput = $true
if ($AcceptEula) {
    $start.ArgumentList.Add('-accepteula')
}
foreach ($argument in '-mm', '-e', '-t', '-n', '2', $game[0].Id, $capture) {
    $start.ArgumentList.Add([string]$argument)
}

$process = [System.Diagnostics.Process]::Start($start)
$captureLog = Join-Path $capture 'ProcDump.log'
try {
    & {
        while ($null -ne ($line = $process.StandardOutput.ReadLine())) {
            $line
        }
    } | Tee-Object -FilePath $captureLog
    $process.WaitForExit()
    $captureExitCode = $process.ExitCode
} finally {
    $process.Dispose()
}

foreach ($filename in 'JC2IndependentTether.log', 'JC2AdvancedConfigurator.log') {
    $log = Join-Path $gameFolder $filename
    if (Test-Path -LiteralPath $log) {
        Copy-Item -LiteralPath $log -Destination $capture
    }
}
if ($captureExitCode -ne 0) {
    if (Select-String -LiteralPath $captureLog -Pattern 'must accept EULA to continue' -Quiet) {
        throw 'ProcDump requires one-time license acceptance. Review the terms in ProcDump.log, then rerun Capture-JC2Exit.ps1 -AcceptEula if you agree.'
    }
    throw "ProcDump exited with code $captureExitCode. See ProcDump.log in $capture."
}
