<#
.SYNOPSIS
Development registration of the SimRacingXR API layer (plan build step 3, IF-10).

.DESCRIPTION
Registers the layer manifest as an implicit OpenXR API layer for the current user:
a DWORD value 0 named by the manifest's absolute path, under
HKCU\Software\Khronos\OpenXR\1\ApiLayers\Implicit. No admin rights needed.
Any other registered copy of the same manifest file name is removed, so only one
SimRacingXR layer is registered.

The layer name and its enable and disable variables come from the manifest. The
manifest of the development build has an enable_environment, so even when registered
the layer loads only in a process started with that variable set, such as through
Start-BenchWithLayer.ps1. Never set the variable user-wide: the layer would load
into every OpenXR app.

Exit code: 0 done (or, with -Status, the state could be read), 1 refused or failed.

.PARAMETER Manifest
The layer manifest, SimRacingXR_Layer.json beside SimRacingXR_Layer.dll.
Default: ..\layer\SimRacingXR_Layer.json relative to this script (the release bundle).
In a source tree, pass the build output, for example build\varjo\Release\SimRacingXR_Layer.json.

.PARAMETER Unregister
Remove this manifest's registration. With -All, remove every registered copy of
the manifest file name.

.PARAMETER Status
Only show the state; change nothing.

.PARAMETER AllowWithoutEnableEnvironment
Register a manifest that has no enable_environment. That layer loads into every
OpenXR app; only for a release build that decides per game (GameProfiles).

.EXAMPLE
powershell -ExecutionPolicy Bypass -File scripts\Register-Layer.ps1
.EXAMPLE
powershell -ExecutionPolicy Bypass -File installer\dev\Register-Layer.ps1 -Manifest build\varjo\Release\SimRacingXR_Layer.json -Status
#>
param(
    [string] $Manifest = (Join-Path $PSScriptRoot '..\layer\SimRacingXR_Layer.json'),
    [switch] $Unregister,
    [switch] $All,
    [switch] $Status,
    [switch] $AllowWithoutEnableEnvironment
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'LayerRegistration.ps1')

function Stop-WithError([string] $Message) {
    Write-Host "ERROR: $Message" -ForegroundColor Red
    exit 1
}

if ($Unregister -and $Status) { Stop-WithError 'Use -Unregister or -Status, not both.' }
if ($All -and -not $Unregister) { Stop-WithError '-All goes with -Unregister.' }

function Show-State($Info, $Registration) {
    Write-Host "SimRacingXR API layer, HKCU\$script:SrxrImplicitKey"
    Write-Host "  manifest       $($Info.Path)"
    if ($Info.Valid) {
        Write-Host "  layer          $($Info.Name) $($Info.ImplementationVersion) (OpenXR $($Info.ApiVersion))"
        Write-Host ("  library        {0} ({1})" -f $Info.LibraryFile, $(if ($Info.LibraryFound) { 'found' } else { 'MISSING' }))
        if ($Info.EnableEnvironment) {
            Write-Host "  enable var     $($Info.EnableEnvironment) (per process only: Start-BenchWithLayer.ps1 sets it for the bench)"
        } else {
            Write-Host '  enable var     none: once registered, the layer loads into every OpenXR app'
        }
        Write-Host "  disable var    $($Info.DisableEnvironment)"
    } else {
        Write-Host "  manifest error $($Info.Error)"
    }
    Write-Host "  state          $($Registration.State)"
    if ($Registration.Error) { Write-Host "  query error    $($Registration.Error)" }
    foreach ($other in $Registration.Others) { Write-Host "  other copy     $other" }
    try {
        $leaf = Get-SrxrLeaf $Info.Path
        foreach ($v in @(Get-SrxrImplicitLayerValues 'LocalMachine')) {
            if (Test-SrxrSameText (Get-SrxrLeaf $v.Name) $leaf) {
                Write-Host ("  HKLM copy      {0} (data {1}; not changed by this script)" -f $v.Name, $v.Data)
            }
        }
    } catch {
        Write-Host "  HKLM           can't read: $($_.Exception.Message)"
    }
    if ($Info.Valid) {
        foreach ($w in @(Get-SrxrEnvironmentWarnings $Info)) { Write-Warning $w }
    }
    Write-Host "registration_state=$($Registration.State)"
}

$info = Read-SrxrLayerManifest $Manifest

if ($Status) {
    $registration = Get-SrxrRegistration $info.Path
    Show-State $info $registration
    if ($registration.State -eq 'QueryFailed') { exit 1 }
    exit 0
}

if ($Unregister) {
    $registration = Get-SrxrRegistration $info.Path
    if ($registration.State -eq 'QueryFailed') { Stop-WithError "Can't read the registry: $($registration.Error)" }
    $remove = @()
    if ($registration.State -eq 'RegisteredHere' -or $registration.State -eq 'RegisteredDisabled') { $remove += $info.Path }
    if ($All) { $remove += $registration.Others }
    $failed = $false
    foreach ($name in $remove) {
        try { Remove-SrxrImplicitLayerValue $name; Write-Host "removed $name" }
        catch { $failed = $true; Write-Warning "can't remove ${name}: $($_.Exception.Message)" }
    }
    if (-not $remove.Count) { Write-Host 'nothing to remove' }
    Show-State $info (Get-SrxrRegistration $info.Path)
    if ($failed) { exit 1 }
    exit 0
}

# Register: refuse what the loader would refuse, or what would load the layer everywhere.
if (-not $info.Valid) { Stop-WithError "Not registered: $($info.Error)" }
if (-not $info.LibraryFound) {
    Stop-WithError "Not registered: library_path `"$($info.LibraryPath)`" in $($info.Path) finds no file at $($info.LibraryFile)"
}
if (-not $info.EnableEnvironment -and -not $AllowWithoutEnableEnvironment) {
    Stop-WithError ("Not registered: $($info.Path) has no enable_environment, so the layer would load into every OpenXR app. " +
        'Build it with SRXR_LAYER_REQUIRE_ENABLE_ENV=ON for the development registration.')
}
$registration = Get-SrxrRegistration $info.Path
if ($registration.State -eq 'QueryFailed') { Stop-WithError "Can't read the registry: $($registration.Error)" }
try {
    Set-SrxrImplicitLayerValue $info.Path 0
} catch {
    Stop-WithError "Not registered: can't write HKCU\$($script:SrxrImplicitKey): $($_.Exception.Message)"
}
Write-Host "registered $($info.Path)"
$failed = $false
foreach ($other in $registration.Others) {
    try { Remove-SrxrImplicitLayerValue $other; Write-Host "removed the other copy $other" }
    catch { $failed = $true; Write-Warning "can't remove the other copy ${other}: $($_.Exception.Message)" }
}
Show-State $info (Get-SrxrRegistration $info.Path)
if ($failed) { exit 1 }
exit 0
