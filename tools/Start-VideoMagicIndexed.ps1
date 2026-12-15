[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$PassThru,
    [switch]$DarkTitleBar,
    [switch]$ClassicTitleBar,
    [switch]$PixelPoints,
    [switch]$DragDrop
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$candidate = Join-Path $root 'dist\VideoMagic'
if ($ClassicTitleBar -or ($PSBoundParameters.ContainsKey('DarkTitleBar') -and -not $DarkTitleBar)) {
    $candidate = Join-Path $root 'builds\internal-indexed-time-preview\Release'
} elseif ($DragDrop) {
    $candidate = Join-Path $root 'builds\internal-drag-seek\Release'
} elseif ($PixelPoints) {
    $candidate = Join-Path $root 'builds\internal-indexed-pixel-points-caption\Release'
} elseif ($DarkTitleBar) {
    $candidate = Join-Path $root 'builds\internal-indexed-dark-title\Release'
}
$manifestPath = Join-Path $candidate 'launch-manifest.json'

try {
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw 'Local build missing. See README.md and run tools\Build-VideoMagic.ps1 first.'
    }
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($manifest.schema -ne 'videomagic-local-launch-v1' -or @($manifest.files).Count -lt 12) {
        throw 'Invalid local launch manifest.'
    }
    foreach ($entry in $manifest.files) {
        if (-not (Test-Path -LiteralPath $entry.path -PathType Leaf)) {
            throw ('Required file is missing: ' + $entry.path)
        }
        $actual = (Get-FileHash -LiteralPath $entry.path -Algorithm SHA256).Hash
        if ($actual -ine $entry.sha256) {
            throw ('File changed since verification: ' + $entry.path)
        }
    }
    $executable = Join-Path $candidate 'VideoMagic.exe'
    if ([IO.Path]::GetFullPath($manifest.executable) -ine [IO.Path]::GetFullPath($executable)) {
        throw 'The manifest does not belong to this candidate.'
    }
    if (Test-Path -LiteralPath (Join-Path $candidate 'libstdc++-6.dll')) {
        throw 'An unexpected private C++ runtime is present in the candidate directory.'
    }
    $systemRoot = [Environment]::GetEnvironmentVariable('SystemRoot')
    $paths = @($manifest.runtime_directory, $manifest.qt_bin,
        (Join-Path $systemRoot 'System32'), $systemRoot,
        (Join-Path $systemRoot 'System32\Wbem'))
    foreach ($directory in $paths) {
        if (-not (Test-Path -LiteralPath $directory -PathType Container)) {
            throw ('Required runtime directory is missing: ' + $directory)
        }
    }
    if ($CheckOnly) {
        [pscustomobject]@{
            valid = $true
            executable = $executable
            checked_files = @($manifest.files).Count
            diagnostics = $false
            session_logs = Join-Path $candidate 'logs'
        }
        return
    }
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $executable
    $start.WorkingDirectory = $candidate
    $start.UseShellExecute = $false
    $start.EnvironmentVariables['PATH'] = $paths -join ';'
    $start.EnvironmentVariables['QT_PLUGIN_PATH'] = $manifest.qt_plugins
    $start.EnvironmentVariables['QT_QPA_PLATFORM_PLUGIN_PATH'] = Join-Path $manifest.qt_plugins 'platforms'
    $start.EnvironmentVariables['QT_QPA_PLATFORM'] = 'windows'
    foreach ($name in @('QT_DEBUG_PLUGINS', 'QT_LOGGING_RULES', 'QT_FORCE_STDERR_LOGGING',
            'QT_MEDIA_BACKEND', 'QT_PLUGIN_PATH_6', 'QML2_IMPORT_PATH', 'QML_IMPORT_PATH')) {
        $start.EnvironmentVariables.Remove($name)
    }
    $process = [Diagnostics.Process]::Start($start)
    $logDirectory = Join-Path $candidate 'logs'
    [void][IO.Directory]::CreateDirectory($logDirectory)
    $logPath = Join-Path $logDirectory ('launch-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '.json')
    $log = [ordered]@{
        pid = $process.Id
        executable = $executable
        launched_at = [DateTimeOffset]::Now.ToString('o')
        manifest = $manifestPath
        child_path = $paths
        diagnostics = $false
        session_logs = $logDirectory
    }
    $encoding = New-Object Text.UTF8Encoding($false)
    [IO.File]::WriteAllText($logPath, ($log | ConvertTo-Json -Depth 4), $encoding)
    if ($PassThru) {
        $process
    } else {
        Write-Host ('VideoMagic internal candidate started. PID: ' + $process.Id)
        Write-Host ('Session logs: ' + $logDirectory)
    }
} catch {
    Write-Error $_
    exit 1
}
