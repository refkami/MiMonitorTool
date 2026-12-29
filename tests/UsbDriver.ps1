# Only on a disposable GitHub-hosted Windows runner. No security-policy changes.
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'CI only' }
$ErrorActionPreference='Stop'
. "$PSScriptRoot\..\windows\usbmic\Acquire.ps1"
$log=Join-Path $env:RUNNER_TEMP 'usbip-setup.log'
$result=Start-Process -FilePath $file -ArgumentList @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/TYPE=compact','/RESTARTEXITCODE=3010',"/LOG=$log") -Wait -PassThru
Write-Host "Installer returned $($result.ExitCode)"
if ($result.ExitCode -notin 0,3010) { Get-Content $log -Tail 25; throw 'Installer failed' }
$pf=[Environment]::GetFolderPath('ProgramFilesX86')
$tool=Get-ChildItem "$pf\Windows Kits\10\bin\10.*\x64\signtool.exe" | Sort-Object FullName -Descending | Select-Object -First 1
foreach ($id in 'usbip2_ude','usbip2_filter') {
    $folder=Get-ChildItem "$env:windir\System32\DriverStore\FileRepository\$id.inf_amd64_*" -Directory | Select-Object -First 1
    if (!$folder) { Get-Content $log -Tail 30; throw "Missing $id" }
    $cat=Join-Path $folder.FullName "$id.cat"
    $sig=Get-AuthenticodeSignature -LiteralPath $cat
    Write-Host "$id catalog $($sig.Status) $($sig.SignerCertificate.Subject)"
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') { throw 'Missing Microsoft signer' }
    foreach ($ext in 'inf','sys') {
        & $tool.FullName verify /kp /c $cat (Join-Path $folder.FullName "$id.$ext")
        if ($LASTEXITCODE) { throw 'Driver signature failed' }
    }
}
Get-ChildItem "$env:ProgramFiles\USBip*" -Recurse -Filter usbip.exe | Select-Object FullName
Get-PnpDevice -PresentOnly | Where-Object FriendlyName -match 'USB.IP|USBip' | Format-Table Status,Class,FriendlyName
