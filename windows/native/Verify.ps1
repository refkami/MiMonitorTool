param([Parameter(Mandatory)][string]$Package)
$ErrorActionPreference='Stop'
$Package=(Resolve-Path -LiteralPath $Package).Path
$cat=Join-Path $Package 'GProMic.cat'
$signature=Get-AuthenticodeSignature -LiteralPath $cat
if ($signature.Status -ne 'Valid' -or
    $signature.SignerCertificate.Subject -notmatch '(^|, )O=Microsoft Corporation(,|$)') {
    throw 'GProMic requires a valid Microsoft-signed catalog.'
}
$pf=[Environment]::GetFolderPath('ProgramFilesX86')
$tool=Get-ChildItem "$pf\Windows Kits\10\bin\10.*\x64\signtool.exe" |
    Sort-Object FullName -Descending | Select-Object -First 1
if (!$tool) { throw 'Missing Windows SDK SignTool.' }
foreach ($name in 'GProMic.inf','GProMic.sys') {
    & $tool.FullName verify /kp /c $cat (Join-Path $Package $name)
    if ($LASTEXITCODE) { throw "Catalog does not cover $name" }
}
$inf=Get-Content -LiteralPath "$Package\GProMic.inf" -Raw
if (!$inf.Contains('ROOT\GProMic') -or $inf.Contains('KSCATEGORY_RENDER')) {
    throw 'Unexpected audio device in package.'
}
