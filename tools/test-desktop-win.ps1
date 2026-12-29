# Windows PowerShell 5.1. Requires the pinned SDK cache and installed Evergreen.
[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-SmokeBrowser {
    Get-CimInstance Win32_Process -Filter "Name='msedgewebview2.exe'" |
        Where-Object { $_.CommandLine -match '\\pino-webview-[0-9a-f-]+\\pino-wv-\{' } |
        Select-Object -ExpandProperty ProcessId
}

$existing = @(Get-SmokeBrowser)
& "$PSScriptRoot\webview\build-win.ps1" -Offline
if ($LASTEXITCODE -ne 0) { throw "WebView2 build or smoke failed with exit code $LASTEXITCODE" }

# WebView2 utility processes can briefly outlive the browser process.
$drain = [Diagnostics.Stopwatch]::StartNew()
while ($true) {
    $remaining = @(Get-SmokeBrowser | Where-Object { $_ -notin $existing })
    if (!$remaining.Count) { break }
    if ($drain.ElapsedMilliseconds -ge 5000) {
        throw "WebView2 smoke processes still running after 5 seconds: $remaining"
    }
    Start-Sleep -Milliseconds 150
}

Write-Host 'Windows desktop passed on GCC and TCC with the offline SDK kit.'
Write-Host 'Verified missing runtime, in-memory assets, CSP, blocked fetch, navigation and popups.'
Write-Host 'Verified JavaScript/native IPC echo, handler release and profile cleanup.'
