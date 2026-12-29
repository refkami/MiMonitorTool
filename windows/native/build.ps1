# Run from an x64 VS 2022 developer prompt with the 26100 SDK.
$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '..\build\native'
$src = "$root\upstream\audio\simpleaudiosample\Source"
$pin = 'bc620750290b6bd463a8168ade5e54255ab9cac7'
if (Test-Path $root) { throw "Use an empty build directory: $root" }
New-Item -ItemType Directory "$root\out","$root\obj" | Out-Null
Push-Location $root
try {
    git init upstream
    git -C upstream sparse-checkout set audio/simpleaudiosample
    git -C upstream remote add origin https://github.com/microsoft/Windows-driver-samples.git
    git -C upstream fetch --depth=1 --filter=blob:none origin $pin
    if ($LASTEXITCODE) { throw 'Could not fetch Microsoft sample' }
    git -C upstream checkout --detach FETCH_HEAD
    if ((git -C upstream rev-parse HEAD) -ne $pin) { throw 'Wrong source revision' }
    python "$PSScriptRoot\prepare.py" $src
    if ($LASTEXITCODE) { throw 'Unexpected source' }
    Copy-Item "$src\GProMic.inf" out
    Copy-Item (Get-ChildItem upstream -Filter 'LICENSE*' -File | Select-Object -First 1).FullName out\Microsoft-LICENSE.txt
    nuget install Microsoft.Windows.WDK.x64 -Version 10.0.26100.6584 -OutputDirectory kits -Source https://api.nuget.org/v3/index.json -NonInteractive -DirectDownload
    if ($LASTEXITCODE) { throw 'WDK unavailable' }
    function KitFile([string]$Name, [string]$PathPattern) {
        $match=Get-ChildItem kits -Recurse -Filter $Name | Where-Object FullName -Match $PathPattern | Select-Object -First 1
        if (!$match) { throw "Missing $Name in $PathPattern" }
        $match.FullName
    }
    $km=Split-Path (KitFile ntddk.h '\\km\\')
    $wdf=Split-Path (KitFile wdf.h '\\kmdf\\1\.31\\')
    $klib=Split-Path (KitFile portcls.lib '\\x64\\')
    $wl=Split-Path (KitFile WdfDriverEntry.lib '\\x64\\.*1\.31\\|\\1\.31\\.*x64\\')
    $cat=KitFile Inf2Cat.exe '\\(x86|x64)\\'
    $inc=Join-Path $env:WindowsSdkDir 'Include\10.0.26100.0\shared'
    $files=Get-ChildItem "$src\Main\*.cpp","$src\Utilities\*.cpp","$src\Filters\*.cpp"
    $flags=@('/nologo','/c','/kernel','/Zp8','/O2','/Z7','/GS','/GR-','/Gz','/W3','/Zc:wchar_t-','/std:c++17','/D_AMD64_','/DAMD64','/D_WIN64','/D_WIN32','/DUNICODE','/D_UNICODE','/DPC_IMPLEMENTATION','/D_USE_WAVERT_','/D_USE_IPortClsRuntimePower','/D_NEW_DELETE_OPERATORS_','/DDEBUG_LEVEL=DEBUGLVL_TERSE','/DNTDDI_VERSION=0x0A00000B','/D_WIN32_WINNT=0x0A00','/DWINVER=0x0A00','/DKMDF_VERSION_MAJOR=1','/DKMDF_VERSION_MINOR=31','/DKMDF_MINIMUM_VERSION_REQUIRED=31',"/I$km","/I$km\crt","/I$inc","/I$wdf","/I$src\Inc","/I$src\Filters","/I$src\Main","/I$src\Utilities",'/Foobj\')
    & cl.exe @flags $files.FullName
    if ($LASTEXITCODE) { throw 'Driver compilation failed' }
    & link.exe /nologo /driver /debug:full /incremental:no /opt:ref /opt:icf /pdb:obj\GProMic.pdb /pdbaltpath:GProMic.pdb /subsystem:native /entry:FxDriverEntry /machine:x64 /nodefaultlib /dynamicbase /nxcompat /integritycheck /out:out\GProMic.sys "/libpath:$klib" "/libpath:$wl" obj\*.obj WdfDriverEntry.lib WdfLdr.lib ntoskrnl.lib hal.lib wmilib.lib portcls.lib stdunk.lib libcntpr.lib BufferOverflowFastFailK.lib ks.lib
    if ($LASTEXITCODE) { throw 'Driver link failed' }
    & $cat "/driver:$root\out" /os:10_CO_X64 /verbose
    if ($LASTEXITCODE -or !(Test-Path out\GProMic.cat)) { throw 'Catalog failed' }
    & makecab.exe /F "$PSScriptRoot\GProMic.ddf"
    if ($LASTEXITCODE -or !(Test-Path out\GProMic-review.cab)) { throw 'CAB creation failed' }
    New-Item -ItemType Directory -Path verify | Out-Null
    & expand.exe -F:* out\GProMic-review.cab verify
    if ($LASTEXITCODE) { throw 'CAB unpack failed' }
    foreach ($original in 'out\GProMic.inf','out\GProMic.sys','out\GProMic.cat','obj\GProMic.pdb') {
        $copy = Get-ChildItem verify -Recurse -Filter (Split-Path $original -Leaf)
        if (!$copy -or (Get-FileHash $original).Hash -ne (Get-FileHash $copy.FullName).Hash) { throw "CAB mismatch: $original" }
    }
    Write-Host 'PASS: verified INF, SYS, CAT and PDB in unsigned CAB'
    Get-FileHash out\GProMic.*
} finally { Pop-Location }
