<#
.SYNOPSIS
Starts the bench app with the SimRacingXR API layer on (or off), for that one process.

.DESCRIPTION
Milestone M1 and plan build step 3 (IF-10). Reads the enable and disable variables
from the layer manifest and sets them only in the bench's own environment: never
in this PowerShell session, never user-wide. With the layer on, the enable
variable is set and the disable variable cleared; with -NoLayer, the enable
variable is cleared and the disable variable set.

Warns, and still starts the bench, when the manifest isn't registered here (run
Register-Layer.ps1 first). The bench runs in -WorkDir (it writes its calibration
there) and its console output goes both to this window and to
%LOCALAPPDATA%\SimRacingXR\logs\bench-console.log (the previous run's log is kept
as bench-console.prev.log). Exits with the bench's exit code.

Arguments this script doesn't know go to the bench unchanged, for example
--use-hands. Put them after -- if one could be read as a parameter of this script.

.PARAMETER Bench
The bench app. Default: ..\bench\SimRacingXR.exe relative to this script (the release bundle).

.PARAMETER Manifest
The layer manifest. Default: ..\layer\SimRacingXR_Layer.json relative to this script.

.PARAMETER NoLayer
Start the bench without the layer, as the comparison run.

.PARAMETER WorkDir
The bench's working directory. Default: %LOCALAPPDATA%\SimRacingXR\bench.

.PARAMETER LoaderDebug
Also set XR_LOADER_DEBUG for the bench (for example info or all), so the OpenXR
loader writes which API layers it loads, in order, into the console log.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts\Start-BenchWithLayer.ps1 -LoaderDebug info -- --use-hands
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string] $Bench = (Join-Path $PSScriptRoot '..\bench\SimRacingXR.exe'),
    [string] $Manifest = (Join-Path $PSScriptRoot '..\layer\SimRacingXR_Layer.json'),
    [switch] $NoLayer,
    [string] $WorkDir = (Join-Path $env:LOCALAPPDATA 'SimRacingXR\bench'),
    [string] $LoaderDebug = '',
    [Parameter(ValueFromRemainingArguments = $true)] [string[]] $BenchArgs = @()
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'LayerRegistration.ps1')

function Stop-WithError([string] $Message) {
    Write-Host "ERROR: $Message" -ForegroundColor Red
    exit 1
}

# One argument as CommandLineToArgvW reads it back.
function ConvertTo-CommandLineArgument([string] $Argument) {
    if ($Argument.Length -gt 0 -and $Argument -notmatch '[\s"]') { return $Argument }
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append('"')
    $backslashes = 0
    foreach ($c in $Argument.ToCharArray()) {
        if ($c -eq [char]'\') { $backslashes++; continue }
        if ($c -eq [char]'"') {
            [void]$sb.Append([char]'\', 2 * $backslashes + 1)
            [void]$sb.Append('"')
        } else {
            if ($backslashes) { [void]$sb.Append([char]'\', $backslashes) }
            [void]$sb.Append($c)
        }
        $backslashes = 0
    }
    if ($backslashes) { [void]$sb.Append([char]'\', 2 * $backslashes) }
    [void]$sb.Append('"')
    return $sb.ToString()
}

# --- Checks ---------------------------------------------------------------------
$benchFull = Resolve-SrxrFullPath $Bench
if (-not (Test-Path -LiteralPath $benchFull -PathType Leaf)) { Stop-WithError "No bench app at $benchFull (use -Bench)" }

$info = Read-SrxrLayerManifest $Manifest
if (-not $info.Valid) {
    if (-not $NoLayer) { Stop-WithError "Can't start with the layer: $($info.Error)" }
    Write-Warning "Can't read the manifest, so the layer's variables are left as they are: $($info.Error)"
}
if (-not $NoLayer) {
    if (-not $info.EnableEnvironment) {
        Write-Warning "$($info.Path) has no enable_environment: if registered, the layer loads into every OpenXR app, not just the bench."
    }
    if (-not $info.LibraryFound) { Write-Warning "The manifest's library_path finds no DLL at $($info.LibraryFile): the loader will skip the layer." }
    $registration = Get-SrxrRegistration $info.Path
    switch ($registration.State) {
        'RegisteredHere' { }
        'QueryFailed' { Write-Warning "Can't read the layer registration: $($registration.Error)" }
        'RegisteredElsewhere' {
            Write-Warning ("Another copy of the layer is registered, not this one: {0}. If it is enabled, the bench gets that copy. Run Register-Layer.ps1 -Manifest `"{1}`"." -f
                ($registration.Others -join ', '), $info.Path)
        }
        default {
            Write-Warning ("The layer is {0}, so the loader won't load it. Run Register-Layer.ps1 -Manifest `"{1}`" first." -f
                $registration.State, $info.Path)
        }
    }
}
if ($info.Valid) {
    foreach ($w in @(Get-SrxrEnvironmentWarnings $info)) { Write-Warning $w }
}

$workFull = Resolve-SrxrFullPath $WorkDir
New-Item -ItemType Directory -Force -Path $workFull | Out-Null
$logDir = Join-Path $env:LOCALAPPDATA 'SimRacingXR\logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$logPath = Join-Path $logDir 'bench-console.log'
if (Test-Path -LiteralPath $logPath) { Move-Item -LiteralPath $logPath (Join-Path $logDir 'bench-console.prev.log') -Force }

# --- The bench's own environment ---------------------------------------------------
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $benchFull
$psi.Arguments = (@($BenchArgs | ForEach-Object { ConvertTo-CommandLineArgument ([string]$_) }) -join ' ')
$psi.WorkingDirectory = $workFull
$psi.UseShellExecute = $false
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$envVars = $psi.EnvironmentVariables  # a copy of this process's environment, for the bench only
if ($info.Valid) {
    if ($NoLayer) {
        if ($info.EnableEnvironment) { $envVars.Remove($info.EnableEnvironment) }
        $envVars[$info.DisableEnvironment] = '1'
    } else {
        if ($info.EnableEnvironment) { $envVars[$info.EnableEnvironment] = '1' }
        $envVars.Remove($info.DisableEnvironment)
    }
}
if ($LoaderDebug) { $envVars['XR_LOADER_DEBUG'] = $LoaderDebug }

$layerText = if ($NoLayer) { 'off' } else { 'on' }
$header = @(
    "# bench-console.log $((Get-Date).ToString('yyyy-MM-ddTHH:mm:ssK'))",
    "# bench $benchFull $($psi.Arguments)",
    "# workdir $workFull",
    "# manifest $($info.Path)",
    "# layer $layerText$(if ($info.Valid) { " ($($info.Name); enable $($info.EnableEnvironment); disable $($info.DisableEnvironment))" })",
    "# XR_LOADER_DEBUG $(if ($LoaderDebug) { $LoaderDebug } else { 'not set' })"
)

# --- Run and tee ---------------------------------------------------------------------
$log = New-Object System.IO.StreamWriter($logPath, $false, (New-Object System.Text.UTF8Encoding($false)))
$log.AutoFlush = $true
try {
    foreach ($line in $header) { $log.WriteLine($line); Write-Host $line }
    try {
        $process = [System.Diagnostics.Process]::Start($psi)
    } catch {
        $log.WriteLine("# failed to start: $($_.Exception.Message)")
        Stop-WithError "Can't start ${benchFull}: $($_.Exception.Message)"
    }
    $readers = @{ out = $process.StandardOutput; err = $process.StandardError }
    $pending = @{ out = $readers.out.ReadLineAsync(); err = $readers.err.ReadLineAsync() }
    while ($pending.Count -gt 0) {
        # Short waits, so Ctrl+C still reaches this script.
        [void][System.Threading.Tasks.Task]::WaitAny([System.Threading.Tasks.Task[]]@($pending.Values), 250)
        foreach ($stream in @($pending.Keys)) {
            $task = $pending[$stream]
            if (-not $task.IsCompleted) { continue }
            $line = $task.Result
            if ($null -eq $line) { $pending.Remove($stream); continue }
            $log.WriteLine($line)
            if ($stream -eq 'err') { Write-Host $line -ForegroundColor Yellow } else { Write-Host $line }
            $pending[$stream] = $readers[$stream].ReadLineAsync()
        }
    }
    $process.WaitForExit()
    $code = $process.ExitCode
    $log.WriteLine("# exit code $code")
    Write-Host "# exit code $code (console log: $logPath)"
} finally {
    $log.Dispose()
}
exit $code
