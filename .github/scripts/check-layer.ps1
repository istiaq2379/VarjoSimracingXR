# Checks the API layer that the src/varjo build makes, for each configuration:
#   - SimRacingXR_Layer.dll and SimRacingXR_Layer.json sit side by side
#   - the manifest is valid JSON, points at the DLL beside it, and carries the layer
#     name and the enable and disable variables that src/varjo/LayerIdentity.cmake sets
#     (the single source of all three, IF-10); the enable variable is required, since
#     build step 3 relies on it to keep a registered layer out of every other process
#   - the DLL exports xrNegotiateLoaderApiLayerInterface and nothing else
#   - the DLL loads no C++ runtime DLL (static runtime, see src/varjo/CMakeLists.txt)
# Writes what it found to -Report, ending with layer_check=PASS or FAIL, and exits 1 on FAIL.
param(
    [Parameter(Mandatory)] [string] $BuildDir,
    [string[]] $Configs = @('Release'),
    [string] $Report = 'layer-check.txt',
    [string] $LayerCMake = 'src/varjo/LayerIdentity.cmake'
)
$ErrorActionPreference = 'Stop'

# The names the manifest must carry, from set(SRXR_LAYER_...) in src/varjo/LayerIdentity.cmake.
$cmakeText = Get-Content -Raw $LayerCMake
function CMakeSetting([string] $name) {
    if ($cmakeText -match ('set\(' + $name + '\s+"([^"]+)"\)')) { return $Matches[1] }
    throw "$name not found in $LayerCMake"
}
$expectedName = CMakeSetting 'SRXR_LAYER_NAME'
$expectedEnable = CMakeSetting 'SRXR_LAYER_ENABLE_ENV'
$expectedDisable = CMakeSetting 'SRXR_LAYER_DISABLE_ENV'
$expectedExports = @('xrNegotiateLoaderApiLayerInterface')
$runtimeDll = '(?i)^(msvcp\d|vcruntime\d|concrt\d|ucrtbase|api-ms-win-crt-)'

$lines = [System.Collections.Generic.List[string]]::new()
$script:failed = $false
function Note([string] $text) { $lines.Add($text); Write-Host $text }
function Fail([string] $text) { $script:failed = $true; Note "FAIL $text" }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$dumpbin = Get-ChildItem -Path (Join-Path $vs 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe') |
    Sort-Object FullName | Select-Object -Last 1
if (-not $dumpbin) { throw "dumpbin.exe not found under $vs" }

foreach ($config in $Configs) {
    $dir = Join-Path $BuildDir $config
    $dll = Join-Path $dir 'SimRacingXR_Layer.dll'
    $json = Join-Path $dir 'SimRacingXR_Layer.json'
    if (-not (Test-Path $dll)) { Fail "${config}: no $dll"; continue }
    if (-not (Test-Path $json)) { Fail "${config}: no manifest beside the DLL ($json)"; continue }

    # Manifest
    try {
        $layer = (Get-Content -Raw $json | ConvertFrom-Json).api_layer
    } catch {
        Fail "${config}: the manifest is not valid JSON: $($_.Exception.Message)"
        continue
    }
    if ($layer.name -ne $expectedName) { Fail "${config}: manifest name is '$($layer.name)', expected '$expectedName'" }
    $target = Join-Path $dir $layer.library_path
    if (-not (Test-Path $target)) { Fail "${config}: manifest library_path '$($layer.library_path)' does not find the DLL" }
    if ($layer.enable_environment -ne $expectedEnable) { Fail "${config}: manifest enable_environment is '$($layer.enable_environment)', expected '$expectedEnable' (configure with SRXR_LAYER_REQUIRE_ENABLE_ENV=ON until GameProfiles decides per game)" }
    if ($layer.disable_environment -ne $expectedDisable) { Fail "${config}: manifest disable_environment is '$($layer.disable_environment)', expected '$expectedDisable'" }
    Note ("layer {0}: {1} ({2} bytes), manifest {3} -> {4}, enable_environment={5}, disable_environment={6}" -f
        $config, (Split-Path $dll -Leaf), (Get-Item $dll).Length, $layer.name, $layer.library_path,
        $(if ($layer.enable_environment) { $layer.enable_environment } else { 'none' }), $layer.disable_environment)

    # Exports: the ordinal, hint, RVA, name rows of dumpbin /exports
    $exports = & $dumpbin.FullName /nologo /exports $dll |
        ForEach-Object { if ($_ -match '^\s+\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)') { $Matches[1] } }
    $exports = @($exports)
    Note ("layer {0}: exports {1}" -f $config, ($(if ($exports.Count) { $exports -join ', ' } else { 'nothing' })))
    if (Compare-Object $expectedExports $exports) { Fail "${config}: expected exactly the exports $($expectedExports -join ', ')" }

    # Imported DLLs: the indented *.dll lines of dumpbin /dependents
    $deps = @(& $dumpbin.FullName /nologo /dependents $dll |
        ForEach-Object { if ($_ -match '^\s+(\S+\.dll)\s*$') { $Matches[1] } })
    Note ("layer {0}: loads {1}" -f $config, ($deps -join ', '))
    $runtime = @($deps | Where-Object { $_ -match $runtimeDll })
    if ($runtime.Count) { Fail "${config}: loads the runtime DLLs $($runtime -join ', '); the layer must link the static runtime" }
}

Note ("layer_check={0}" -f $(if ($script:failed) { 'FAIL' } else { 'PASS' }))
$lines | Set-Content -Encoding utf8 $Report
if ($script:failed) { exit 1 }
