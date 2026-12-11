[CmdletBinding()]
param([switch]$Update, [switch]$Check)

$ErrorActionPreference = 'Stop'
$releaseBase = 'https://movpushmov.dev/teyra-language/releases'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$architecture = $env:PROCESSOR_ARCHITEW6432
if (-not $architecture) { $architecture = $env:PROCESSOR_ARCHITECTURE }
if ($architecture -notin @('AMD64', 'ARM64')) { throw 'Teyra requires 64-bit Windows.' }
$platform = 'windows-x64'
$installedVersion = $null
if ($Update) {
    $root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\..')).Path
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot '.teyra-install') -PathType Leaf)) {
        throw 'This installation is not managed by the Teyra installer.'
    }
    $installedVersion = Split-Path -Leaf (Split-Path -Parent $PSScriptRoot)
} elseif ($env:TEYRA_INSTALL_DIR) {
    if (-not [IO.Path]::IsPathRooted($env:TEYRA_INSTALL_DIR)) {
        throw 'TEYRA_INSTALL_DIR must be an absolute path.'
    }
    $root = [IO.Path]::GetFullPath($env:TEYRA_INSTALL_DIR)
} else {
    $root = Join-Path $env:LOCALAPPDATA 'Teyra'
}

function Write-AtomicText([string]$Path, [string]$Text) {
    $temporary = "$Path.$([Guid]::NewGuid()).tmp"
    try {
        [IO.File]::WriteAllText($temporary, $Text, [Text.Encoding]::ASCII)
        if ([IO.File]::Exists($Path)) {
            [IO.File]::Replace($temporary, $Path, [NullString]::Value)
        } else {
            [IO.File]::Move($temporary, $Path)
        }
    } finally {
        if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
}

if (-not $Check) { [IO.Directory]::CreateDirectory($root) | Out-Null }
$stageParent = $root
if ($Check) { $stageParent = [IO.Path]::GetTempPath() }
$stage = Join-Path $stageParent ('.teyra-install-' + [Guid]::NewGuid())
[IO.Directory]::CreateDirectory($stage) | Out-Null
$lock = $null

try {
    $catalog = Join-Path $stage 'preview.txt'
    Invoke-WebRequest -UseBasicParsing "$releaseBase/preview.txt" -OutFile $catalog
    $lines = @(Get-Content -LiteralPath $catalog)
    if ($lines.Count -lt 3 -or $lines[0] -cne 'teyra-preview-v1') { throw 'Invalid release channel.' }
    if ($lines[1] -cnotmatch '^version (v[0-9]+\.[0-9]+\.[0-9]+-preview\.[0-9]+)$') {
        throw 'Invalid release version.'
    }
    $version = $Matches[1]
    $asset = "teyra-$platform.zip"
    $assets = @($lines | Where-Object { $_ -cmatch "^$platform [0-9a-f]{64} $([Regex]::Escape($asset))$" })
    if ($assets.Count -ne 1) { throw "No verified archive for $platform." }
    $checksum = ($assets[0] -split ' ')[1]

    if ($Check) {
        if ($installedVersion -ceq $version) {
            Write-Host "Teyra Release Preview $version is up to date."
        } else {
            Write-Host "Teyra Release Preview $version is available for $platform."
        }
        return
    }

    $lock = [IO.File]::Open((Join-Path $root '.update-lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $versions = Join-Path $root 'versions'
    $destination = Join-Path $versions $version
    $bin = Join-Path $root 'bin'
    [IO.Directory]::CreateDirectory($versions) | Out-Null
    [IO.Directory]::CreateDirectory($bin) | Out-Null
    $launcher = Join-Path $bin 'teyra.cmd'
    if ([IO.File]::Exists($launcher) -and
        -not ([IO.File]::ReadAllText($launcher).Contains('rem Teyra Release Preview launcher'))) {
        throw "$launcher belongs to another installation."
    }

    if ([IO.Directory]::Exists($destination)) {
        $receipt = Join-Path $destination 'bin\.teyra-install'
        if (-not ([IO.File]::Exists((Join-Path $destination 'bin\teyra.exe'))) -or
            -not [IO.File]::Exists($receipt) -or [IO.File]::ReadAllText($receipt).Trim() -cne $checksum) {
            throw "The existing $version does not match the release."
        }
    } else {
        $archive = Join-Path $stage $asset
        Invoke-WebRequest -UseBasicParsing "$releaseBase/$version/$asset" -OutFile $archive
        if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -cne $checksum) {
            throw 'Download checksum does not match the release.'
        }

        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = [IO.Compression.ZipFile]::OpenRead($archive)
        try {
            foreach ($entry in $zip.Entries) {
                $name = $entry.FullName.Replace('\', '/').TrimEnd('/')
                if (($name -cne 'bin' -and -not $name.StartsWith('bin/')) -or
                    $name -match '(^|/)\.{1,2}(/|$)|[:*?"<>|]|[. ](/|$)' -or
                    (($entry.ExternalAttributes -shr 16) -band 0xf000) -eq 0xa000) {
                    throw 'Invalid path or file type in the release archive.'
                }
            }
        } finally {
            $zip.Dispose()
        }

        $unpacked = Join-Path $stage 'unpacked'
        [IO.Compression.ZipFile]::ExtractToDirectory($archive, $unpacked)
        $executable = Join-Path $unpacked 'bin\teyra.exe'
        if (-not [IO.File]::Exists($executable) -or
            -not [IO.File]::Exists((Join-Path $unpacked 'bin\teyra-update.ps1'))) {
            throw 'The release is missing its executable or updater.'
        }
        & $executable --version
        if ($LASTEXITCODE -ne 0) { throw 'The downloaded compiler did not start.' }
        [IO.File]::WriteAllText((Join-Path $unpacked 'bin\.teyra-install'), $checksum)
        [IO.Directory]::Move($unpacked, $destination)
    }

    $launcherText = @'
@echo off
rem Teyra Release Preview launcher
setlocal DisableDelayedExpansion
set /p "TEYRA_RELEASE="<"%~dp0teyra-active"
"%~dp0..\versions\%TEYRA_RELEASE%\bin\teyra.exe" %*
exit /b %errorlevel%
'@
    if (-not [IO.File]::Exists($launcher)) {
        Write-AtomicText $launcher ($launcherText -replace '\r?\n', "`r`n")
    }
    Write-AtomicText (Join-Path $bin 'teyra-active') "$version`r`n"
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $expanded = @($userPath -split ';' | ForEach-Object { [Environment]::ExpandEnvironmentVariables($_).TrimEnd('\') })
    if ($expanded[0] -ne $bin) {
        $remaining = @($userPath -split ';' | Where-Object {
            $_ -and [Environment]::ExpandEnvironmentVariables($_).TrimEnd('\') -ne $bin
        })
        [Environment]::SetEnvironmentVariable('Path', ((@($bin) + $remaining) -join ';'), 'User')
    }
    if (($env:Path -split ';')[0] -ne $bin) { $env:Path = "$bin;$env:Path" }
    Write-Host "Installed Teyra Release Preview $version. Open a new terminal if teyra is not on your PATH yet."
    Write-Host 'Run teyra self-update to update it.'
} finally {
    if ($lock) { $lock.Dispose() }
    Remove-Item -LiteralPath $stage -Recurse -Force
}
