# Run from Windows PowerShell 5.1. Set TCC to override the kit compiler.
[CmdletBinding()]
param(
    [string]$OutDir = "$HOME\.pino\cache\sqlite",
    [string]$CacheDir = "$HOME\.pino\cache\vendor",
    [string]$ArchivePath,
    [switch]$SkipProbe
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$pin = Get-Content -Raw -LiteralPath "$PSScriptRoot\manifest.json" | ConvertFrom-Json
$name = [IO.Path]::GetFileName($pin.url)
$stem = [IO.Path]::GetFileNameWithoutExtension($name)
$utf8 = New-Object Text.UTF8Encoding($false)

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}

function Get-Sha256([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

$out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$work = Join-Path ([IO.Path]::GetTempPath()) ("pino-sqlite-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $zip = Join-Path $work $name
    $download = $false
    if (!$ArchivePath) {
        $ArchivePath = Join-Path $CacheDir $name
        $download = !(Test-Path -LiteralPath $ArchivePath)
    }
    if ($download) {
        Invoke-WebRequest -UseBasicParsing -Uri $pin.url -OutFile $zip
    } else {
        Copy-Item -LiteralPath $ArchivePath -Destination $zip
    }
    if ((Get-Sha256 $zip) -ne $pin.sha256) { throw "SHA-256 mismatch for $name" }
    if ($download) {
        New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null
        Copy-Item -LiteralPath $zip -Destination $ArchivePath
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $work)
    Copy-Item -LiteralPath "$work\$stem\sqlite3.h","$work\$stem\sqlite3.c","$PSScriptRoot\probe.c" -Destination $work
    $header = [IO.File]::ReadAllText("$work\sqlite3.h")
    foreach ($item in @("VERSION_NUMBER $($pin.version_number)", "SOURCE_ID ""$($pin.source_id)""", "VERSION ""$($pin.version)""")) {
        $key, $value = $item.Split(' ', 2)
        if ($header -cnotmatch "(?m)^#define SQLITE_$key\s+$([regex]::Escape($value))\r?$") {
            throw "Mismatched SQLite $key"
        }
    }

    Push-Location -LiteralPath $work
    try {
        $target = Invoke-Checked gcc @('-dumpmachine')
        if ($target -ne 'x86_64-w64-mingw32') { throw "Expected MinGW x64, found $target" }
        $flags = @('-O2', '-fno-lto') + @($pin.compile_defines | ForEach-Object { "-D$_" })
        $dllFlags = @('-O2', '-shared', '-Wl,--export-all-symbols,--no-insert-timestamp')
        Invoke-Checked gcc ($flags + @('-c', 'sqlite3.c', '-o', 'sqlite3.o'))
        Invoke-Checked ar @('rcs', 'libpino_sqlite3.a', 'sqlite3.o')
        # Keep the kit filename stable and expose the pin in Windows file properties.
        $version = $pin.version.Replace('.', ',') + ',0'
        $resource = @"
1 VERSIONINFO
FILEVERSION $version
PRODUCTVERSION $version
FILETYPE 2
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "FileVersion", "$($pin.version)"
            VALUE "ProductVersion", "$($pin.version)"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
"@
        [IO.File]::WriteAllText("$work\version.rc", $resource, $utf8)
        Invoke-Checked windres @('version.rc', '-O', 'coff', '-o', 'version.o')
        Invoke-Checked gcc ($dllFlags + @('sqlite3.o', 'version.o', '-o', 'pino_sqlite3.dll'))

        if (!$SkipProbe) {
            $tcc = $env:TCC
            if (!$tcc) {
                $tcc = "$PSScriptRoot\..\..\tooling\tcc\tcc.exe"
                if (!(Test-Path -LiteralPath $tcc)) { $tcc = "$HOME\.pino\tooling\tcc\tcc.exe" }
                if (!(Test-Path -LiteralPath $tcc)) { $tcc = 'tcc.exe' }
            }
            $strict = @('-std=c99', '-pedantic-errors', '-Wall', '-Wextra', '-Werror')
            Invoke-Checked gcc ($strict + @('-DPROBE_STATIC','probe.c','libpino_sqlite3.a','-o','static.exe'))
            Invoke-Checked gcc ($strict + @('-DPROBE_WIN32_DLL','probe.c','-o','dynamic.exe'))
            Invoke-Checked $tcc @('-DPROBE_WIN32_DLL','probe.c','-o','tiny.exe')
            foreach ($mode in @('static','dynamic','tiny')) {
                New-Item -ItemType Directory -Path $mode | Out-Null
                Push-Location -LiteralPath $mode
                try {
                    Write-Host "Running $mode probe"
                    Invoke-Checked "$work\$mode.exe" @()
                } finally {
                    Pop-Location
                }
            }
        }

        $hashes = [ordered]@{}
        foreach ($file in @('libpino_sqlite3.a','pino_sqlite3.dll','sqlite3.h')) {
            $hashes[$file] = Get-Sha256 $file
        }
        $record = [ordered]@{
            source = $pin
            target = $target
            compiler = (Invoke-Checked gcc @('--version'))[0]
            flags = $flags
            dll_flags = $dllFlags
            system_libs = @()
            probed = !$SkipProbe
            artifacts = $hashes
        }
        $json = ($record | ConvertTo-Json -Depth 6).Replace("`r`n","`n")
        [IO.File]::WriteAllText("$work\build-manifest.json", "$json`n", $utf8)
        New-Item -ItemType Directory -Force -Path $out | Out-Null
        foreach ($file in @($hashes.Keys) + 'build-manifest.json') {
            Copy-Item -LiteralPath $file -Destination $out -Force
        }
    } finally {
        Pop-Location
    }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
