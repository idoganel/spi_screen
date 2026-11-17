[CmdletBinding()]
param([string]$ReferenceRevision = 'HEAD', [int]$Frames = 4000)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$root = Join-Path $repo 'build/f3'
$reference = Join-Path $root 'reference'
$host_debug = Join-Path $repo 'build/host/Debug'
# Compile the reference sources rather than copying an executable (AV blocks copies).
# git show is read-only; this script never changes the index, refs or worktree source.
foreach ($directory in @($root, $reference)) {
    if (Test-Path -LiteralPath $directory) {
        $item = Get-Item -LiteralPath $directory -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Expected regular worktree build directory: $directory"
        }
    }
}
New-Item -ItemType Directory -Force -Path $reference | Out-Null
foreach ($file in @('ui/ui_fan.c', 'ui/ui_fan.h', 'ui/ui_demo.c', 'ui/ui_demo.h', 'ui/ui_bench.c', 'sim/sim_main.c')) {
    $source = & git -C $repo show "${ReferenceRevision}:$file"
    if ($LASTEXITCODE) { throw "Cannot read reference $file" }
    $source | Set-Content -LiteralPath (Join-Path $reference (Split-Path $file -Leaf)) -Encoding UTF8
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'MSVC not found' }
$vc_version = (Get-Content (Join-Path $vs 'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
$vc = Join-Path $vs "VC/Tools/MSVC/$vc_version"
$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
$sdk_version = Get-ChildItem (Join-Path $sdk 'Include') -Directory |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
$saved_include = $env:INCLUDE
$saved_lib = $env:LIB
$saved_temp = $env:TEMP
$saved_tmp = $env:TMP
Push-Location $reference
try {
    $env:TEMP = $reference
    $env:TMP = $reference
    $env:INCLUDE = "${vc}/include;${sdk}/Include/${sdk_version}/ucrt;${sdk}/Include/${sdk_version}/shared;${sdk}/Include/${sdk_version}/um"
    $env:LIB = "${vc}/lib/x86;${sdk}/Lib/${sdk_version}/ucrt/x86;${sdk}/Lib/${sdk_version}/um/x86"
    $args_compile = @('/nologo', '/std:c11', '/Od', '/Ob0', '/MDd', '/RTC1', '/Zi', '/Zc:preprocessor',
        '/DWIN32', '/D_WINDOWS', '/D_DEBUG', '/DLV_KCONFIG_IGNORE', '/W4', '/WX', '/D_CRT_SECURE_NO_WARNINGS',
        '/DWIN32_LEAN_AND_MEAN', '/DNOMINMAX', '/DSPI_TARGET_HOST=1', '/DLV_PROF=0',
        '/DLV_CONF_INCLUDE_SIMPLE', "/I${repo}/config", "/I${repo}/third_party/lvgl", "/I${repo}/ui",
        "/I${repo}/sim", "/I${repo}/common", "/I${repo}/assets", '/Fespi_sim_reference.exe',
        'sim_main.c', 'ui_fan.c', 'ui_demo.c', 'ui_bench.c', "${repo}/ui/ui_fan_atlas.c", "${repo}/sim/sim_assets.c",
        '/link', '/debug', "${repo}/build/host/third_party/lvgl/Debug/lvgl.lib", "${host_debug}/spi_assets.lib",
        "${host_debug}/draw_prof.lib", 'user32.lib', 'gdi32.lib')
    & (Join-Path $vc 'bin/Hostx64/x86/cl.exe') @args_compile
    if ($LASTEXITCODE) { throw 'Reference build failed' }
    $samples = @()
    for ($repeat = 1; $repeat -le 3; ++$repeat) {
        foreach ($variant in @('before', 'after')) {
            $exe = if ($variant -eq 'before') { Join-Path $reference 'spi_sim_reference.exe' } else { Join-Path $host_debug 'spi_sim.exe' }
            $output = & $exe --bench $Frames --scene fan --format rgb565s --demo realistic
            if ($LASTEXITCODE -or $output -notmatch 'avg=([0-9.]+)') { throw "Bench failed: $output" }
            Write-Host "$variant $repeat $output"
            $samples += [pscustomobject]@{ variant = $variant; repeat = $repeat; render_us = [double]$Matches[1]; output = $output }
        }
    }
    $samples | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root 'host-metrics.json') -Encoding UTF8
}
finally {
    $env:INCLUDE = $saved_include
    $env:LIB = $saved_lib
    $env:TEMP = $saved_temp
    $env:TMP = $saved_tmp
    Pop-Location
}
