[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Config = 'Debug',
    [switch]$Clean,
    [switch]$Profile,
    # Defaults match this PC's winget installs; environment variables override them.
    [string]$WingetPackages = $(if ($env:SPI_WINGET_PACKAGES) { $env:SPI_WINGET_PACKAGES } else { Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages' }),
    [string]$LlvmMingwBin = $env:SPI_LLVM_MINGW_BIN,
    [string]$CMakeBin = $env:SPI_CMAKE_BIN,
    [string]$NinjaDir = $env:SPI_NINJA_DIR,
    [string]$PythonDir = $(if ($env:SPI_PYTHON_DIR) { $env:SPI_PYTHON_DIR } else { 'C:\python3' }),
    [string]$FfmpegBin = $(if ($env:SPI_FFMPEG_BIN) { $env:SPI_FFMPEG_BIN } else { 'C:\dev\tools\ffmpeg\ffmpeg-9.1-essentials_build\bin' })
)

$ErrorActionPreference = 'Stop'
$repo_root = Split-Path -Parent $PSScriptRoot
$build_root = Join-Path $repo_root 'build'
$host_build = Join-Path $build_root 'host-mingw'
$saved_environment = @{}
$exit_code = 1

function Set-CheckEnvironment([string]$Name, [string]$Value) {
    if (-not $saved_environment.ContainsKey($Name)) {
        $saved_environment[$Name] = [Environment]::GetEnvironmentVariable($Name, 'Process')
    }
    [Environment]::SetEnvironmentVariable($Name, $Value, 'Process')
}

function Find-ToolDir([string]$Given, [string]$PackageGlob, [string]$Leaf, [string]$Exe) {
    if ($Given) {
        if (-not (Test-Path -LiteralPath (Join-Path $Given $Exe))) { throw "$Exe not found in $Given" }
        return $Given
    }
    $roots = @(Get-ChildItem -Path (Join-Path $WingetPackages $PackageGlob) -Directory -ErrorAction SilentlyContinue)
    foreach ($root in $roots) {
        $hit = Get-ChildItem -LiteralPath $root.FullName -Recurse -Filter $Exe -File -ErrorAction SilentlyContinue |
            Where-Object { $_.DirectoryName -like "*$Leaf" -or -not $Leaf } | Select-Object -First 1
        if ($hit) { return $hit.DirectoryName }
    }
    throw "$Exe not found under $WingetPackages ($PackageGlob); pass the matching parameter."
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
    foreach ($directory in @($build_root, $host_build, (Join-Path $build_root 'temp'))) {
        $absolute = [IO.Path]::GetFullPath($directory)
        if (-not $absolute.StartsWith($repo_root + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw "Build directory escapes workspace: $absolute"
        }
        if (Test-Path -LiteralPath $directory) {
            $item = Get-Item -LiteralPath $directory -Force
            if (-not $item.PSIsContainer -or $item.LinkType) {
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

    $llvm = Find-ToolDir $LlvmMingwBin 'MartinStorsjo.LLVM-MinGW*' 'bin' 'i686-w64-mingw32-clang.exe'
    $cmake_dir = Find-ToolDir $CMakeBin 'Kitware.CMake*' 'bin' 'cmake.exe'
    $ninja_dir = Find-ToolDir $NinjaDir 'Ninja-build.Ninja*' '' 'ninja.exe'
    # Process-local PATH only: python3 must win over Python 2.7, ffmpeg for the A/V tests.
    $path_parts = @($llvm, $cmake_dir, $ninja_dir, $PythonDir)
    if (Test-Path -LiteralPath (Join-Path $FfmpegBin 'ffmpeg.exe')) { $path_parts += $FfmpegBin }
    else { Write-Host "WARNING: ffmpeg.exe not found in $FfmpegBin; ffmpeg tests will skip or fail." }
    Set-CheckEnvironment 'PATH' (($path_parts -join ';') + ';' + $env:PATH)
    if (-not (Test-Path -LiteralPath (Join-Path $PythonDir 'python.exe'))) { throw "python.exe not found in $PythonDir" }

    $clang = (Join-Path $llvm 'i686-w64-mingw32-clang.exe') -replace '\\', '/'
    $clangxx = (Join-Path $llvm 'i686-w64-mingw32-clang++.exe') -replace '\\', '/'
    Invoke-CheckCommand 'cmake' @('-S', '.', '-B', 'build/host-mingw', '-G', 'Ninja',
            "-DCMAKE_BUILD_TYPE=$Config", '-DSPI_TOOLCHAIN=mingw',
            "-DCMAKE_C_COMPILER=$clang", "-DCMAKE_CXX_COMPILER=$clangxx",
            "-DLV_PROF=$([int]$Profile.IsPresent)") (Join-Path $host_build 'check-configure.log')
    Invoke-CheckCommand 'cmake' @('--build', 'build/host-mingw', '--', '-k', '0') (Join-Path $host_build "check-$Config-build.log")
    Invoke-CheckCommand 'ctest' @('--test-dir', 'build/host-mingw', '--output-on-failure',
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
if ($exit_code -eq 0) { Write-Host "CHECK PASS (mingw, $Config, i686 clang; our sources -Wall -Wextra -Werror)" }
else { Write-Host 'CHECK FAIL (mingw)' }
exit $exit_code
