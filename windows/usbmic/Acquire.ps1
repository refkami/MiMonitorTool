# Retain the original distribution; never re-sign or modify its driver files.
$ErrorActionPreference='Stop'
$dir=Join-Path $PSScriptRoot '..\build\usbmic'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$file=Join-Path $dir 'USBip-0.9.8.1-x64.exe'
Invoke-WebRequest -Uri 'https://github.com/vadimgrn/usbip-win2/releases/download/v.0.9.8.1/USBip-0.9.8.1-x64.exe' -OutFile $file
if ((Get-FileHash $file).Hash -ne '38cad6d4432b52d5bb9409d9ad03b72fdffc4ada4cd3a48fbeca1a2752a8518a') { throw 'Unexpected USBip installer' }
$sig=Get-AuthenticodeSignature $file
Write-Host "Pinned SHA-256 OK. Installer wrapper signature: $($sig.Status) $($sig.SignerCertificate.Subject)"
if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notlike '*O=Cloudyne Systems (Scheibling Consulting AB),*') { throw 'USBip installer signature mismatch' }
