# Windows PowerShell 5.1. Downloads only the SDK, never the browser runtime.
[CmdletBinding()]
param(
    [string]$CacheDir = "$env:USERPROFILE\.pino\cache\webview",
    [string]$OutDir = (Join-Path $CacheDir 'win-x64'),
    [switch]$Offline,
    [switch]$SkipProbe
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$pin = Get-Content -LiteralPath "$PSScriptRoot\manifest.json" -Raw | ConvertFrom-Json
$artifacts = $pin.artifacts.win_x64
$name = [IO.Path]::GetFileName($pin.url)
$cache = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($CacheDir)
$out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$archive = Join-Path $cache $name

function Confirm-Hash([string]$Path, [string]$Expected) {
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $Expected) { throw "SHA-256 mismatch for $Path (got $actual)" }
    return $actual
}

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}

$abi = [IO.Path]::GetFullPath("$PSScriptRoot\..\..\runtime-re\webview")
$flags = @('-std=c99', '-pedantic-errors', '-O2', '-Wall', '-Wextra', '-Werror')
$adapter = 'pino_webview_win.dll'

function Build-Adapter {
    $target = Invoke-Checked gcc @('-dumpmachine')
    if ($target -ne 'x86_64-w64-mingw32') { throw "Expected MinGW x64, found $target" }
    # MIDL emits MSVC pragmas and initialized extern IIDs. Treat only the SDK
    # as a system include so GCC 16 still enforces strict warnings on our C.
    Invoke-Checked gcc ($flags + @('-shared', '-DCOBJMACROS', '-isystem', $out, "-I$abi",
        "$PSScriptRoot\win\host.c", '-lole32', '-luser32', '-lgdi32', '-lshell32', '-lshlwapi',
        '-luuid', '-o', "$work\$adapter"))
    [IO.File]::Copy("$work\$adapter", "$out\$adapter", $true)
    $hashes[$adapter] = (Get-FileHash -LiteralPath "$out\$adapter" -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Test-Smoke([string]$Compiler, [string[]]$Options, [string]$Label) {
    $exe = "$work\smoke-$Label.exe"
    Invoke-Checked $Compiler ($Options + @("-I$abi", "$PSScriptRoot\win\smoke.c", '-luser32', '-o', $exe))
    Write-Host "Running $Label WebView2 smoke..."
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute = $false
    $start.RedirectStandardInput = $true
    $start.EnvironmentVariables['PINO_WEBVIEW_SMOKE_DLL'] = "$out\$adapter"
    $start.EnvironmentVariables['TEMP'] = $work
    $start.EnvironmentVariables['TMP'] = $work
    $process = [Diagnostics.Process]::Start($start)
    try {
        $process.StandardInput.Close()
        if (!$process.WaitForExit(90000)) {
            $process.Kill()
            $process.WaitForExit()
            throw "$Label WebView2 smoke timed out"
        }
        if ($process.ExitCode -ne 0) { throw "$Label smoke failed with exit code $($process.ExitCode)" }
        if (Get-ChildItem -LiteralPath $work -Filter 'pino-wv-*' -Force) {
            throw "$Label left a WebView2 profile behind"
        }
    } finally {
        $process.Dispose()
    }
}

function Test-Kit {
    $source = "$PSScriptRoot\probe_win.c"
    Invoke-Checked gcc ($flags + @('-municode', '-isystem', $out, $source, '-lole32', '-o', "$work\probe.exe"))
    Invoke-Checked "$work\probe.exe" @("$out\WebView2Loader.dll")

    $tcc = $env:TCC
    if (!$tcc) {
        $tcc = "$PSScriptRoot\..\..\tooling\tcc\tcc.exe"
        if (!(Test-Path -LiteralPath $tcc)) { $tcc = "$HOME\.pino\tooling\tcc\tcc.exe" }
        if (!(Test-Path -LiteralPath $tcc)) { $tcc = 'tcc.exe' }
    }
    Invoke-Checked $tcc @('-Werror', '-DPROBE_ABI_ONLY', $source, '-o', "$work\abi.exe")
    Invoke-Checked "$work\abi.exe" @()
    Write-Host "TCC SDK-free WebView ABI v1 passed."
    Test-Smoke gcc $flags 'GCC'
    Test-Smoke $tcc @('-Werror') 'TCC'
}

if ($pin.abi_version -ne 1) { throw 'Expected WebView ABI v1' }
$work = Join-Path ([IO.Path]::GetTempPath()) ("pino-webview-" + [guid]::NewGuid())
[IO.Directory]::CreateDirectory($work) | Out-Null
try {
    $package = Join-Path $work $name
    $download = !(Test-Path -LiteralPath $archive -PathType Leaf)
    if ($download) {
        if ($Offline) { throw "Offline cache miss. Expected $archive" }
        Write-Host "Downloading $($pin.url)"
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing -Uri $pin.url -OutFile $package
    } else {
        [IO.File]::Copy($archive, $package)
    }
    $digest = Confirm-Hash $package $pin.sha256
    if ($download) {
        [IO.Directory]::CreateDirectory($cache) | Out-Null
        [IO.File]::Copy($package, $archive)
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($package)
    $hashes = [ordered]@{}
    try {
        # Exact entry lookup only. Never use a ZIP path as a destination.
        $files = [ordered]@{
            header = 'WebView2.h'
            loader_dll = 'WebView2Loader.dll'
            license_file = 'LICENSE.txt'
        }
        foreach ($key in $files.Keys) {
            $path = $artifacts.$key
            if ($path -match '(^/|\\|:|(^|/)\.\.?(/|$))') { throw "Unsafe entry $path" }
            $entry = $zip.GetEntry($path)
            if (!$entry) { throw "Missing SDK entry $path" }
            $file = $files[$key]
            $dest = Join-Path $work $file
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest)
            $hashes[$file] = Confirm-Hash $dest $artifacts."$($key)_sha256"
        }
    } finally {
        $zip.Dispose()
    }

    [IO.Directory]::CreateDirectory($out) | Out-Null
    foreach ($file in $hashes.Keys) {
        [IO.File]::Copy("$work\$file", "$out\$file", $true)
    }
    Build-Adapter
    if (!$SkipProbe) { Test-Kit }

    $record = [ordered]@{
        package = $pin.package
        version = $pin.version
        sha256 = $digest
        target = 'win-x64'
        abi_version = $pin.abi_version
        probed = !$SkipProbe
        artifacts = $hashes
    }
    $json = ($record | ConvertTo-Json -Depth 4).Replace("`r`n", "`n")
    [IO.File]::WriteAllText("$out\build-manifest.json", "$json`n", [Text.UTF8Encoding]::new($false))
    [IO.File]::Copy("$out\build-manifest.json", "$out\kit-manifest.json", $true)
    Write-Host "Verified $($pin.package) $($pin.version) in $out"
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
