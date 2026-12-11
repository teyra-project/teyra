# Direct3D 12 native compile/link gate.
#
# Runs on Windows only. It compiles the flat ABI smoke probe with the C
# compiler, compiles native/gpu/d3d12.cpp into teyra_d3d12.dll with the C++/COM
# shim and links d3d12/dxgi/d3dcompiler. If a Teyra compiler and the portable
# GPU core are present, it also checks the Windows-only source gate.
#
# The macOS host has no Windows SDK, so d3d12_windows_ci.sh fails closed there.
param(
    [string]$Configuration = "Release",
    [string]$Teyra = "",
    [switch]$SkipSourceCheck
)

$ErrorActionPreference = "Stop"

if (-not $IsWindows -and $env:OS -ne "Windows_NT") {
    Write-Error "Windows toolchain required: Direct3D 12 native compilation needs MSVC and the Windows SDK"
    exit 1
}

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$native = Join-Path $root "native/gpu"
$tests = Join-Path $native "tests"
$outDir = Join-Path $root ".build/gpu/d3d12"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Find-VsWhere {
    $candidates = @(
        (Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"),
        (Join-Path $env:ProgramFiles "Microsoft Visual Studio\Installer\vswhere.exe")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) { return $candidate }
    }
    return $null
}

$vswhere = Find-VsWhere
if (-not $vswhere) {
    Write-Error "Windows toolchain required: vswhere.exe was not found; install Visual Studio with the Desktop development with C++ workload"
    exit 1
}
$installation = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $installation) {
    Write-Error "Windows toolchain required: no MSVC x64 toolset was found"
    exit 1
}
$vcvars = Join-Path $installation "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    Write-Error "Windows toolchain required: vcvars64.bat was not found"
    exit 1
}

# Import the MSVC environment into this PowerShell process.
$vcvarsCommand = "`"$vcvars`" >nul && set"
cmd /c $vcvarsCommand | ForEach-Object {
    if ($_ -match "^(.*?)=(.*)$") {
        Set-Item -Path ("Env:" + $matches[1]) -Value $matches[2]
    }
}

if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    Write-Error "Windows toolchain required: cl.exe was not found after vcvars64"
    exit 1
}

$optimization = if ($Configuration -eq "Debug") { "/Od" } else { "/O2" }
$abiExe = Join-Path $outDir "d3d12_abi_smoke.exe"
$dll = Join-Path $outDir "teyra_d3d12.dll"

Write-Host "Compiling the ABI layout probe"
& cl.exe /nologo /std:c11 /W4 /WX $optimization "/Fe:$abiExe" (Join-Path $tests "d3d12_abi_smoke.c")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $abiExe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Compiling teyra_d3d12.dll"
& cl.exe /nologo /std:c++17 /EHsc /W4 $optimization /DUNICODE /D_UNICODE /LD "/Fe:$dll" `
    (Join-Path $native "d3d12.cpp") d3d12.lib dxgi.lib d3dcompiler.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (-not (Test-Path $dll)) {
    Write-Error "link did not produce teyra_d3d12.dll"
    exit 1
}

$sourceGate = Join-Path $root "tests/gpu/d3d12_availability_test.te"
$coreFacade = Join-Path $root "std/gpu/index.te"
if (-not $SkipSourceCheck -and (Test-Path $sourceGate) -and (Test-Path $coreFacade)) {
    if (-not $Teyra) {
        $Teyra = $env:TEYRA_COMPILER
    }
    if (-not $Teyra) {
        $Teyra = Join-Path $root "bin/teyra.exe"
    }
    if (-not (Test-Path $Teyra)) {
        Write-Error "Windows toolchain required: a Teyra compiler is needed for the source gate (set -Teyra or TEYRA_COMPILER)"
        exit 1
    }
    Write-Host "Checking the Windows-only source gate"
    & $Teyra test $sourceGate --target x86_64-pc-windows-msvc
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} elseif (-not $SkipSourceCheck) {
    Write-Host "Source gate skipped: std/gpu core is absent; rebase after the core slice."
}

Write-Host "Direct3D 12 native compile/link gate passed: $dll"
