[CmdletBinding()]
param([string]$QtRoot = 'E:\Qt', [switch]$Portable)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'builds\local-release'
if ($Portable) { $build = Join-Path $root 'builds\portable-release' }
$app = Join-Path $root 'dist\VideoMagic'
$engine = Join-Path $root 'third_party\libmpv\indexed'
$qt = Join-Path $QtRoot '6.11.1\mingw_64'
$compiler = Join-Path $QtRoot 'Tools\mingw1310_64\bin'
$cmake = Join-Path $QtRoot 'Tools\CMake_64\bin\cmake.exe'
$ninja = Join-Path $QtRoot 'Tools\Ninja\ninja.exe'
$manifest = Join-Path $engine 'runtime-manifest.json'
$qtFiles = @('bin\Qt6Core.dll','bin\Qt6Concurrent.dll','bin\Qt6Gui.dll',
    'bin\Qt6Widgets.dll','bin\Qt6Svg.dll','plugins\iconengines\qsvgicon.dll',
    'plugins\imageformats\qsvg.dll','plugins\platforms\qwindows.dll')
$qtPaths = @($qtFiles | ForEach-Object { Join-Path $qt $_ })
$required = @($cmake,$ninja,"$compiler\g++.exe",$manifest,"$engine\libmpv.dll.a",
    "$engine\libmpv-2.dll","$root\third_party\ffmpeg\bin\ffmpeg.exe",
    "$root\third_party\ffmpeg\bin\ffprobe.exe") + $qtPaths
foreach ($file in $required) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing dependency: $file" }
}
$modules = (Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json).verified_modules
foreach ($entry in $modules.PSObject.Properties) {
    if ((Get-FileHash -LiteralPath (Join-Path $engine $entry.Name)).Hash -ine $entry.Value) {
        throw "Engine mismatch: $($entry.Name)"
    }
}
$options = @('-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_CXX_COMPILER:FILEPATH=$compiler\g++.exe",
    "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja", "-DCMAKE_PREFIX_PATH:PATH=$qt",
    "-DLIBMPV_ROOT:PATH=$engine", "-DLIBMPV_INCLUDE_DIR:PATH=$root\third_party\libmpv\include",
    "-DVIDEOMAGIC_MPV_RUNTIME_MANIFEST:FILEPATH=$manifest", '-DVIDEOMAGIC_USE_LIBMPV=ON',
    '-DVIDEOMAGIC_LIBMPV_INDEXED=ON', '-DVIDEOMAGIC_DARK_TITLE_BAR=ON',
    '-DVIDEOMAGIC_ENABLE_PLAYBACK_DIAGNOSTICS=OFF', '-DVIDEOMAGIC_BUILD_PLAYBACK_TESTS=OFF')
$options += "-DVIDEOMAGIC_PORTABLE:BOOL=$([int]$Portable.IsPresent)"
$oldPath = $env:Path
try {
    $env:Path = "$compiler;$qt\bin;$env:SystemRoot\System32;$env:SystemRoot"
    & $cmake -S $root -B $build -G Ninja @options
    if ($LASTEXITCODE) { throw 'CMake configuration failed.' }
    & $cmake --build $build --target VideoMagic --parallel 4
    if ($LASTEXITCODE) { throw 'Compilation failed.' }
} finally {
    $env:Path = $oldPath
}

if ($Portable) { return }

# Keep objects and CMake state out of the launch directory.
[void](New-Item -ItemType Directory -Force -Path "$app\tools\ffmpeg\bin")
$runtime = @('VideoMagic.exe','libmpv-2.dll','tools\ffmpeg\bin\ffmpeg.exe','tools\ffmpeg\bin\ffprobe.exe')
$paths = $qtPaths + @($manifest) + @(Get-ChildItem -LiteralPath $engine -File -Filter '*.dll' |
    Select-Object -ExpandProperty FullName)
foreach ($relative in $runtime) {
    $target = Join-Path $app $relative
    Copy-Item -LiteralPath (Join-Path $build $relative) -Destination $target
    $paths += $target
}
$files = foreach ($file in $paths) {
    @{path=$file; sha256=(Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash}
}
@{
    schema='videomagic-local-launch-v1'; executable="$app\VideoMagic.exe"
    runtime_directory=$engine; qt_bin="$qt\bin"; qt_plugins="$qt\plugins"
    diagnostics=$false; local_internal_only=$true; files=$files
} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$app\launch-manifest.json" -Encoding UTF8
& "$PSScriptRoot\Start-VideoMagicIndexed.ps1" -CheckOnly
