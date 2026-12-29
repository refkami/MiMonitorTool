# Only the ephemeral CI user, before attaching our synthetic device.
$ErrorActionPreference='Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'CI only' }
$endpoints = @(Get-PnpDevice -PresentOnly | Where-Object { $_.Class -eq 'AudioEndpoint' -and $_.InstanceId -like 'SWD\MMDEVAPI\{0.0.1.*' })
if ($endpoints.Count) { throw 'Unexpected capture hardware on CI runner' }
Get-Service Audiosrv,AudioEndpointBuilder,camsvc | Format-Table Name,Status,StartType
$base='HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\microphone'
$created=@()
try {
    foreach ($key in $base,"$base\NonPackaged") {
        if (Test-Path $key) {
            if ((Get-ItemProperty $key).Value -eq 'Deny') { throw 'Microphone denied' }
            continue
        }
        New-Item $key -Force | Out-Null
        $created += $key
        New-ItemProperty $key -Name Value -PropertyType String -Value Allow | Out-Null
    }
    & .\UsbAttach.exe
    if ($LASTEXITCODE) { throw "Recording test failed ($LASTEXITCODE)" }
} finally {
    [array]::Reverse($created)
    foreach ($key in $created) { Remove-Item $key -Recurse -Force }
}
