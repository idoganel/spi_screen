[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Config = 'Debug',
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent $PSScriptRoot
$build_root = Join-Path $repo_root 'build'
$host_build = Join-Path $build_root 'host'
$saved_environment = @{}
$exit_code = 1

function Set-CheckEnvironment([string]$Name, [string]$Value) {
    $saved_environment[$Name] = [Environment]::GetEnvironmentVariable($Name, 'Process')
    [Environment]::SetEnvironmentVariable($Name, $Value, 'Process')
}

function Invoke-CheckCommand([string]$Command, [string[]]$Arguments, [string]$Log) {
    Write-Host ("Running: {0} {1}" -f $Command, ($Arguments -join ' '))
    $previous_preference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $Command @Arguments 2>&1 | ForEach-Object {
            $line = $_.ToString()
            Write-Host $line
            $line
        } | Set-Content -LiteralPath $Log -Encoding UTF8 -ErrorAction Stop
        $command_exit = $LASTEXITCODE
    }
    finally { $ErrorActionPreference = $previous_preference }
    if ($command_exit -ne 0) { throw "$Command failed with exit code $command_exit. See $Log" }
}

Push-Location $repo_root
try {
    # Reject redirected paths before deletion or writing compiler scratch files.
    foreach ($directory in @($build_root, $host_build, (Join-Path $build_root 'temp'))) {
        $absolute = [IO.Path]::GetFullPath($directory)
        if (-not $absolute.StartsWith($repo_root + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw "Build directory escapes workspace: $absolute"
        }
        if (Test-Path -LiteralPath $directory) {
            $item = Get-Item -LiteralPath $directory -Force
            if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Build path must be a regular directory: $directory"
            }
        }
    }
    if ($Clean -and (Test-Path -LiteralPath $host_build)) {
        Remove-Item -LiteralPath $host_build -Recurse -Force
    }
    New-Item -ItemType Directory -Path $host_build -Force | Out-Null
    $temp_path = Join-Path $build_root 'temp'
    New-Item -ItemType Directory -Path $temp_path -Force | Out-Null
    Set-CheckEnvironment 'TEMP' $temp_path
    Set-CheckEnvironment 'TMP' $temp_path

    # Explicit SDK/toolset paths avoid MSBuild's per-user SDK probing and tracker
    # scratch writes outside the repo (same approach as doom_cc35's sandbox mode).
    $sdk_root = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
    $sdk_version = Get-ChildItem -LiteralPath (Join-Path $sdk_root 'Include') -Directory |
        Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
    if (-not $sdk_version) { throw 'Windows SDK not found.' }
    foreach ($name in @('WindowsSdkDir', 'TargetPlatformSdkPath', 'UniversalCRTSdkDir', 'UniversalCRTSdkDir_10')) {
        Set-CheckEnvironment $name ($sdk_root.TrimEnd('\') + '\')
    }
    Set-CheckEnvironment 'TargetPlatformDisplayName' 'Windows 10 SDK'
    Set-CheckEnvironment 'DisableRegistryUse' 'true'
    Set-CheckEnvironment 'UCRTVersion' $sdk_version
    Set-CheckEnvironment 'WindowsSDKVersion' ($sdk_version + '\')
    Set-CheckEnvironment 'WindowsTargetPlatformVersion' $sdk_version
    Set-CheckEnvironment 'TrackFileAccess' 'false'
    Set-CheckEnvironment 'MinimalRebuildFromTracking' 'false'
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs_path = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $vs_path) { throw 'MSVC Build Tools not found.' }
    $vc_path = (Join-Path $vs_path 'VC') + '\'
    $vc_version = (Get-Content -LiteralPath (Join-Path $vc_path 'Auxiliary\Build\Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
    $vc_tools = (Join-Path $vc_path "Tools\MSVC\$vc_version") + '\'
    $vc_targets = Get-ChildItem -LiteralPath (Join-Path $vs_path 'MSBuild\Microsoft\VC') -Directory |
        Where-Object { $_.Name -match '^v\d+$' } |
        Sort-Object { [int]$_.Name.Substring(1) } -Descending | Select-Object -First 1
    if (-not $vc_targets) { throw 'MSVC targets not found.' }
    $vc_suffix = $vc_targets.Name.Substring(1)
    Set-CheckEnvironment "VCInstallDir_$vc_suffix" $vc_path
    Set-CheckEnvironment 'VCToolsVersion' $vc_version
    Set-CheckEnvironment "VCToolsInstallDir_$vc_suffix" $vc_tools
    $tracking_props = Join-Path $host_build 'check-no-tracking.props'
    @'
<Project>
  <ItemDefinitionGroup>
    <ClCompile><MinimalRebuildFromTracking>false</MinimalRebuildFromTracking></ClCompile>
    <Lib><MinimalRebuildFromTracking>false</MinimalRebuildFromTracking></Lib>
    <Link><MinimalRebuildFromTracking>false</MinimalRebuildFromTracking></Link>
  </ItemDefinitionGroup>
</Project>
'@ | Set-Content -LiteralPath $tracking_props -Encoding UTF8

    if (-not (Test-Path -LiteralPath (Join-Path $host_build 'CMakeCache.txt'))) {
        Invoke-CheckCommand 'cmake' @('-S', '.', '-B', 'build/host', '-A', 'Win32',
            "-DCMAKE_SYSTEM_VERSION=$sdk_version",
            '-DCMAKE_VS_GLOBALS=TrackFileAccess=false;MinimalRebuildFromTracking=false') (Join-Path $host_build 'check-configure.log')
    }
    Invoke-CheckCommand 'cmake' @('--build', 'build/host', '--config', $Config, '--',
        '/nologo', '/clp:NoSummary', '/p:DisableRegistryUse=true',
        "/p:WindowsTargetPlatformVersion=$sdk_version", '/p:TrackFileAccess=false',
        '/p:MinimalRebuildFromTracking=false', "/p:ForceImportBeforeCppTargets=$tracking_props") (Join-Path $host_build "check-$Config-build.log")
    Invoke-CheckCommand 'ctest' @('--test-dir', 'build/host', '-C', $Config, '--output-on-failure',
        '--no-tests=error', '--output-junit', (Join-Path $host_build "check-$Config-tests.xml")) (Join-Path $host_build "check-$Config-tests.log")
    $exit_code = 0
}
catch { Write-Host ("CHECK error: " + $_.Exception.Message) }
finally {
    foreach ($name in $saved_environment.Keys) {
        [Environment]::SetEnvironmentVariable($name, $saved_environment[$name], 'Process')
    }
    Pop-Location
}
if ($exit_code -eq 0) {
    # Firmware's platform-independent helpers have their own standalone CTest project.
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'test-fw-host.ps1')
    if ($LASTEXITCODE -ne 0) { $exit_code = 1; Write-Host 'CHECK error: firmware host tests failed' }
}
if ($exit_code -eq 0) { Write-Host "CHECK PASS ($Config, Win32; our sources /W4 /WX)" }
else { Write-Host 'CHECK FAIL' }
exit $exit_code
