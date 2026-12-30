# Exercise only the disposable runner with no other capture hardware.
$ErrorActionPreference='Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'CI only' }
$endpoints = @(Get-PnpDevice -PresentOnly | Where-Object { $_.Class -eq 'AudioEndpoint' -and $_.InstanceId -like 'SWD\MMDEVAPI\{0.0.1.*' })
if ($endpoints.Count) { throw 'Unexpected capture hardware on CI runner' }
$output = & .\UsbAttach.exe
$code = $LASTEXITCODE
$output | Write-Host
# Keep the job red and report the precise unverified step. No permission changes.
if ($code -eq 4 -and @($output | Where-Object { $_ -match '^client->Initialize.*HRESULT 80070005$' }).Count -eq 2) {
    'recording=access-denied' >> $env:GITHUB_OUTPUT
}
if ($code) { throw "Recording test failed ($code)" }
