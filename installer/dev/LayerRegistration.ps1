# Shared by Register-Layer.ps1 and Start-BenchWithLayer.ps1: dot-source it.
# The PowerShell side of src/openxr/LayerRegistration (IF-10, build step 3): the same
# manifest checks and the same registration states, so the scripts and the launcher
# agree. The manifest is the single source of the layer name and its enable and
# disable variables; nothing here repeats them.
# Windows PowerShell 5.1 or later.

$script:SrxrImplicitKey = 'Software\Khronos\OpenXR\1\ApiLayers\Implicit'

# An absolute, normalised path, whether or not the file exists.
function Resolve-SrxrFullPath([string] $Path) {
    $p = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
    return [System.IO.Path]::GetFullPath($p)
}

# The part after the last '\' or '/'. Not [IO.Path]::GetFileName, which throws on
# characters it doesn't like in a registry value name.
function Get-SrxrLeaf([string] $Path) {
    return $Path.Substring($Path.LastIndexOfAny([char[]]@('\', '/')) + 1)
}

function Test-SrxrSameText([string] $A, [string] $B) {
    return [string]::Equals($A.Replace('/', '\'), $B.Replace('/', '\'), [System.StringComparison]::OrdinalIgnoreCase)
}

# Reads the layer manifest with the checks of readLayerManifest() in
# src/openxr/LayerRegistration: file_format_version and api_layer's name,
# library_path, api_version, implementation_version and disable_environment must be
# strings. Returns an object whose Valid says whether it passed and Error why not.
function Read-SrxrLayerManifest([string] $ManifestPath) {
    $full = Resolve-SrxrFullPath $ManifestPath
    $info = [pscustomobject]@{
        Valid = $false; Error = ''; Path = $full
        Name = ''; LibraryPath = ''; LibraryFile = ''; LibraryFound = $false
        ApiVersion = ''; ImplementationVersion = ''
        EnableEnvironment = ''; DisableEnvironment = ''
    }
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) { $info.Error = "no manifest file at $full"; return $info }
    try {
        $doc = Get-Content -LiteralPath $full -Raw -Encoding UTF8 | ConvertFrom-Json
    } catch {
        $info.Error = "${full}: not valid JSON: $($_.Exception.Message)"; return $info
    }
    if (-not ($doc.file_format_version -is [string]) -or -not $doc.file_format_version) {
        $info.Error = "${full}: no `"file_format_version`""; return $info
    }
    $layer = $doc.api_layer
    if ($null -eq $layer -or $layer -is [string] -or $layer -is [array]) {
        $info.Error = "${full}: no `"api_layer`" object"; return $info
    }
    $fields = [ordered]@{
        name = 'Name'; library_path = 'LibraryPath'; api_version = 'ApiVersion'
        implementation_version = 'ImplementationVersion'; disable_environment = 'DisableEnvironment'
    }
    foreach ($key in $fields.Keys) {
        $value = $layer.$key
        if (-not ($value -is [string]) -or -not $value) {
            $info.Error = "${full}: `"api_layer`" has no `"$key`" string"
            if ($key -eq 'disable_environment') { $info.Error += '; the loader ignores an implicit layer without it' }
            return $info
        }
        $info.($fields[$key]) = $value
    }
    if ($null -ne $layer.enable_environment) {
        if (-not ($layer.enable_environment -is [string])) { $info.Error = "${full}: `"enable_environment`" must be a string"; return $info }
        $info.EnableEnvironment = $layer.enable_environment
    }

    # The loader looks a bare file name up on the system search path; ours must sit beside the manifest.
    $lib = $info.LibraryPath
    if ($lib.IndexOfAny([char[]]@('\', '/')) -lt 0) {
        $info.Error = "${full}: library_path `"$lib`" is a bare file name, which the loader looks up on the system search path; it must name the DLL relative to the manifest"
        return $info
    }
    try {
        if ([System.IO.Path]::IsPathRooted($lib)) {
            $info.LibraryFile = [System.IO.Path]::GetFullPath($lib)
        } else {
            $info.LibraryFile = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine((Split-Path -Parent $full), $lib))
        }
    } catch {
        $info.Error = "${full}: library_path `"$lib`" is not a usable path: $($_.Exception.Message)"
        return $info
    }
    $info.LibraryFound = Test-Path -LiteralPath $info.LibraryFile -PathType Leaf
    $info.Valid = $true
    return $info
}

# Hive: CurrentUser or LocalMachine. Always the 64-bit view, as a 64-bit game's loader sees it.
function Get-SrxrImplicitLayerValues([string] $Hive = 'CurrentUser') {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::$Hive, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $key = $base.OpenSubKey($script:SrxrImplicitKey, $false)
        if (-not $key) { return @() }
        try {
            $values = foreach ($n in $key.GetValueNames()) {
                $kind = $key.GetValueKind($n)
                [pscustomobject]@{
                    Name = $n
                    IsDword = ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord)
                    Data = $key.GetValue($n, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                }
            }
            return @($values)
        } finally { $key.Close() }
    } finally { $base.Close() }
}

function Set-SrxrImplicitLayerValue([string] $Name, [int] $Data) {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $key = $base.CreateSubKey($script:SrxrImplicitKey)
        try { $key.SetValue($Name, $Data, [Microsoft.Win32.RegistryValueKind]::DWord) } finally { $key.Close() }
    } finally { $base.Close() }
}

function Remove-SrxrImplicitLayerValue([string] $Name) {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $key = $base.OpenSubKey($script:SrxrImplicitKey, $true)
        if (-not $key) { return }
        try { $key.DeleteValue($Name, $false) } finally { $key.Close() }
    } finally { $base.Close() }
}

# The states of queryRegistration() in src/openxr/LayerRegistration:
# NotRegistered, RegisteredHere, RegisteredDisabled, RegisteredElsewhere, QueryFailed.
function Get-SrxrRegistration([string] $ManifestPath) {
    $full = Resolve-SrxrFullPath $ManifestPath
    $leaf = Get-SrxrLeaf $full
    $status = [pscustomobject]@{ State = 'NotRegistered'; Others = @(); Error = ''; Path = $full }
    try {
        $values = @(Get-SrxrImplicitLayerValues 'CurrentUser')
    } catch {
        $status.State = 'QueryFailed'; $status.Error = $_.Exception.Message; return $status
    }
    $enabled = $false; $disabled = $false; $others = @()
    foreach ($v in $values) {
        if (Test-SrxrSameText $v.Name $full) {
            if ($v.IsDword -and $v.Data -eq 0) { $enabled = $true } else { $disabled = $true }
        } elseif (Test-SrxrSameText (Get-SrxrLeaf $v.Name) $leaf) {
            $others += $v.Name
        }
    }
    $status.Others = $others
    if ($enabled) { $status.State = 'RegisteredHere' }
    elseif ($disabled) { $status.State = 'RegisteredDisabled' }
    elseif ($others.Count) { $status.State = 'RegisteredElsewhere' }
    return $status
}

# Warnings about the layer's variables set outside a single process (plan build step 3:
# the enable variable stays per process).
function Get-SrxrEnvironmentWarnings($Info) {
    $warnings = @()
    foreach ($scope in 'User', 'Machine') {
        if ($Info.EnableEnvironment -and [Environment]::GetEnvironmentVariable($Info.EnableEnvironment, $scope)) {
            $warnings += "$($Info.EnableEnvironment) is set for the whole $scope, so the layer loads into every OpenXR app. Remove it: [Environment]::SetEnvironmentVariable('$($Info.EnableEnvironment)', `$null, '$scope')"
        }
        if ($Info.DisableEnvironment -and [Environment]::GetEnvironmentVariable($Info.DisableEnvironment, $scope)) {
            $warnings += "$($Info.DisableEnvironment) is set for the whole $scope, so the layer never loads (Start-BenchWithLayer.ps1 clears it for the bench only)."
        }
    }
    return $warnings
}
