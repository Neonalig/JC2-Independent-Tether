param([string]$ProcDump)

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
foreach ($argument in '-mm', '-e', '-t', '-n', '1', $game[0].Id, $capture) {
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
$dump = Get-ChildItem -LiteralPath $capture -File -Filter '*.dmp' |
    Where-Object Length -GT 0 | Select-Object -First 1
if ($dump -and ($captureExitCode -eq 0 -or
        (Select-String -LiteralPath $captureLog -Pattern 'Dump \d+ complete:' -Quiet))) {
    Write-Host "Saved dump $($dump.FullName)"
    return
}
if (Select-String -LiteralPath $captureLog -Pattern 'must accept EULA to continue' -Quiet) {
    throw "Review the terms in $captureLog. If you agree, run & '$ProcDump' -accepteula -? once, then retry the capture."
}
throw "ProcDump exited with code $captureExitCode before completing a dump. See $captureLog."
