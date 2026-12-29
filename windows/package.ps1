#Requires -Version 7.0
param(
    [ValidatePattern('^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$')]
    [string]$Version = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'VERSION.txt') -Raw).Trim(),
    [string]$IsccPath,
    [string]$SignedMicDriver
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $PSScriptRoot 'build\Release'
$outputDir = Join-Path $PSScriptRoot 'dist'
$stageDir = Join-Path $PSScriptRoot ('build\packages\payload-' + [guid]::NewGuid().ToString('N'))

if (-not (Test-Path -LiteralPath (Join-Path $buildDir 'GProControl.exe'))) {
    throw 'Run windows/build.ps1 first.'
}

$programFilesX86 = [Environment]::GetFolderPath('ProgramFilesX86')
$programFiles = [Environment]::GetFolderPath('ProgramFiles')
$localPrograms = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'Programs'

if (-not $IsccPath) {
    $compiler = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($compiler) { $IsccPath = $compiler.Source }
    foreach ($candidate in @(
        "$programFilesX86\Inno Setup 6\ISCC.exe",
        "$programFiles\Inno Setup 7\ISCC.exe",
        "$localPrograms\Inno Setup 6\ISCC.exe",
        "$localPrograms\Inno Setup 7\ISCC.exe"
    )) {
        if (-not $IsccPath -and (Test-Path -LiteralPath $candidate)) { $IsccPath = $candidate }
    }
}

$vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$redistRoot = Join-Path $vsPath 'VC\Redist\MSVC'
$crtDir = Get-ChildItem -LiteralPath $redistRoot -Directory |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending |
    ForEach-Object { Join-Path $_.FullName 'x64\Microsoft.VC143.CRT' } |
    Where-Object { Test-Path -LiteralPath $_ } |
    Select-Object -First 1

New-Item -ItemType Directory -Path $stageDir, $outputDir -Force | Out-Null
$excludedExtensions = @('.pdb', '.ilk', '.lib', '.exp', '.obj', '.iobj', '.ipdb', '.log')
foreach ($file in Get-ChildItem -LiteralPath $buildDir -Recurse -File) {
    if ($file.Extension -in $excludedExtensions) { continue }
    $relative = [IO.Path]::GetRelativePath($buildDir, $file.FullName)
    $destination = Join-Path $stageDir $relative
    New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
    Copy-Item -LiteralPath $file.FullName -Destination $destination
}
if ($crtDir) {
    Get-ChildItem -LiteralPath $crtDir -Filter '*.dll' -File | Copy-Item -Destination $stageDir -Force
}
Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE') -Destination $stageDir

$zipPath = Join-Path $outputDir "GProControl-$Version-Windows-x64.zip"
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath }
[IO.Compression.ZipFile]::CreateFromDirectory($stageDir, $zipPath, [IO.Compression.CompressionLevel]::Optimal, $false)

if ($SignedMicDriver -and (!$IsccPath -or !(Test-Path -LiteralPath $IsccPath))) { throw 'Missing Inno Setup.' }
$artifacts = @($zipPath)
if ($IsccPath -and (Test-Path -LiteralPath $IsccPath)) {
    $defines=@()
    if ($SignedMicDriver) {
        $packageDir=Join-Path $stageDir 'NativeMic'
        New-Item -ItemType Directory -Path $packageDir -ErrorAction Stop | Out-Null
        foreach ($file in 'GProMic.inf','GProMic.sys','GProMic.cat','Microsoft-LICENSE.txt') {
            Copy-Item -LiteralPath (Join-Path $SignedMicDriver $file) -Destination $packageDir
        }
        & "$PSScriptRoot\native\Verify.ps1" -Package $packageDir
        & cl.exe /nologo /std:c++17 /EHsc /MT "$PSScriptRoot\native\Setup.cpp" "/Fo$packageDir\Setup.obj" "/Fe:$packageDir\GProMicSetup.exe"
        if ($LASTEXITCODE) { throw 'Setup helper compilation failed.' }
        Remove-Item -LiteralPath "$packageDir\Setup.obj"
        $defines+=('/DNativeMic')
    }
    & $IsccPath @defines "/DAppVersion=$Version" "/DSourceDir=$stageDir" "/DOutputDir=$outputDir" (Join-Path $PSScriptRoot 'installer\GProControl.iss')
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE." }
    $artifacts += (Join-Path $outputDir "GProControl-$Version-Windows-x64-Setup.exe")
}

$hashLines = foreach ($path in $artifacts) {
    $hash = Get-FileHash -LiteralPath $path -Algorithm SHA256
    '{0}  {1}' -f $hash.Hash.ToLowerInvariant(), [IO.Path]::GetFileName($path)
}
$hashLines | Set-Content -LiteralPath (Join-Path $outputDir "GProControl-$Version-Windows-x64-SHA256SUMS.txt") -Encoding utf8
Get-Item -LiteralPath $artifacts | Select-Object Name, Length
