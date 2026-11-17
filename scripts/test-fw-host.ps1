[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo_root 'build/fw-host-tests'
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP
$saved_environment = @{}
function Set-FwTestEnvironment([string]$Name, [string]$Value) {
    $saved_environment[$Name] = [Environment]::GetEnvironmentVariable($Name, 'Process')
    [Environment]::SetEnvironmentVariable($Name, $Value, 'Process')
}
try {
    foreach ($directory in @((Join-Path $repo_root 'build'), $build)) {
        if (Test-Path -LiteralPath $directory) {
            $item = Get-Item -LiteralPath $directory -Force
            if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Build path must be a regular directory: $directory"
            }
        }
    }
    New-Item -ItemType Directory -Path (Join-Path $build 'temp') -Force | Out-Null
    $env:TEMP = Join-Path $build 'temp'
    $env:TMP = $env:TEMP
    # Follow doom_cc35/check.ps1: avoid user SDK discovery and tracker IPC in
    # restricted sessions. Use installed system SDK/toolset directories directly.
    $sdk_root = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
    $sdk = Get-ChildItem -LiteralPath (Join-Path $sdk_root 'Include') -Directory |
        Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (-not $sdk) { throw 'No installed system Windows SDK.' }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'Visual Studio C++ tools not found.' }
    $vc = (Join-Path $vs 'VC') + '\'
    $vc_version = (Get-Content (Join-Path $vc 'Auxiliary/Build/Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
    $vc_tools = (Join-Path $vc "Tools/MSVC/$vc_version") + '\'
    $targets = Get-ChildItem (Join-Path $vs 'MSBuild/Microsoft/VC') -Directory |
        Where-Object { $_.Name -match '^v\d+$' } |
        Sort-Object { [int]$_.Name.Substring(1) } -Descending | Select-Object -First 1
    foreach ($name in @('WindowsSdkDir', 'TargetPlatformSdkPath', 'UniversalCRTSdkDir', 'UniversalCRTSdkDir_10')) {
        Set-FwTestEnvironment $name ($sdk_root + '\')
    }
    Set-FwTestEnvironment 'TargetPlatformDisplayName' 'Windows 10 SDK'
    Set-FwTestEnvironment 'DisableRegistryUse' 'true'
    Set-FwTestEnvironment 'UCRTVersion' $sdk.Name
    Set-FwTestEnvironment 'WindowsSDKVersion' ($sdk.Name + '\')
    Set-FwTestEnvironment 'WindowsTargetPlatformVersion' $sdk.Name
    Set-FwTestEnvironment 'TrackFileAccess' 'false'
    Set-FwTestEnvironment 'MinimalRebuildFromTracking' 'false'
    Set-FwTestEnvironment ("VCInstallDir_" + $targets.Name.Substring(1)) $vc
    Set-FwTestEnvironment 'VCToolsVersion' $vc_version
    Set-FwTestEnvironment ("VCToolsInstallDir_" + $targets.Name.Substring(1)) $vc_tools
    & cmake -S (Join-Path $repo_root 'tests/fw') -B $build -A Win32 "-DCMAKE_SYSTEM_VERSION=$($sdk.Name)" '-DCMAKE_VS_GLOBALS=TrackFileAccess=false;MinimalRebuildFromTracking=false'
    if ($LASTEXITCODE) { throw 'Host firmware configure failed.' }
    & cmake --build $build --config Debug -- /p:DisableRegistryUse=true /p:TrackFileAccess=false /p:MinimalRebuildFromTracking=false "/p:ForceImportBeforeCppTargets=$(Join-Path $repo_root 'tests/fw/no_tracking.props')"
    if ($LASTEXITCODE) { throw 'Host firmware build failed.' }
    & ctest --test-dir $build -C Debug --output-on-failure
    if ($LASTEXITCODE) { throw 'Host firmware tests failed.' }
}
finally {
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
    foreach ($name in $saved_environment.Keys) {
        [Environment]::SetEnvironmentVariable($name, $saved_environment[$name], 'Process')
    }
}
