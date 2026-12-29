# By default package the installed compiler. CI checks the exact archive it uploads.
param([string]$Archive = '', [string]$PinoExe = '')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot\..").Path
$work = Join-Path ([IO.Path]::GetTempPath()) ("Pino Kit Smoke " + [guid]::NewGuid())
if ($work.StartsWith("$repo\", [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Set TEMP to a directory outside the checkout.'
}
$utf8 = [Text.UTF8Encoding]::new($false)
$saved = @{}
function Invoke-KitCheck([string]$Command, [string]$Expected) {
    $lines = cmd.exe /d /c ".\pino.exe $Command < NUL 2>&1"
    $code = $LASTEXITCODE
    $actual = ($lines -join [char]10).Trim()
    if ($code -ne 0 -or $actual -cne $Expected) {
        throw "pino $Command exited $code. Expected '$Expected', got '$actual'."
    }
    Write-Host $actual
}
try {
    New-Item -ItemType Directory -Path $work | Out-Null
    if (!$Archive) {
        & "$repo\.github\scripts\package-selfhost.ps1" -OutputDir $work -PinoExe $PinoExe
        $Archive = "$work\pino-selfhost-windows-x64.zip"
    }
    $Archive = (Resolve-Path -LiteralPath $Archive).Path
    $hash = (Get-FileHash $Archive -Algorithm SHA256).Hash
    if ((Get-Content -LiteralPath "$Archive.sha256" -Raw).Trim() -ne "$hash  $(Split-Path $Archive -Leaf)") {
        throw 'Archive checksum mismatch.'
    }
    $kit = Join-Path $work ([IO.Path]::GetFileNameWithoutExtension($Archive))
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($Archive, $work)
    foreach ($file in 'runtime-re\str\str_ryu.inc', 'runtime-re\tls\tls_win32.inc', 'runtime-re\numeric\half.inc',
        'tooling\tcc\tcc.exe', 'LICENSE', 'THIRD_PARTY_NOTICES.md') {
        if (!(Test-Path "$kit\$file" -PathType Leaf)) { throw "Missing $file" }
    }
    if (Test-Path "$kit\runtime-re\tests") { throw 'Unexpected runtime tests.' }
    $manifest = Get-Content "$kit\kit-manifest.json" -Raw | ConvertFrom-Json
    if ($manifest.schemaVersion -ne 1 -or $manifest.commit -notmatch '^[0-9a-f]{40}$' -or
        $manifest.target -ne 'windows-x64' -or !$manifest.compiler -or
        $manifest.binarySha256 -ne (Get-FileHash "$kit\pino.exe" -Algorithm SHA256).Hash -or
        $manifest.fileCount -ne @(Get-ChildItem $kit -File -Recurse -Force).Count -or
        $manifest.runtimeFiles -ne @(Get-ChildItem "$kit\runtime-re" -File -Recurse).Count -or
        $manifest.stdlibModules -ne @(Get-ChildItem "$kit\stdlib" -Directory).Count) {
        throw 'Invalid kit manifest.'
    }

    # Absolute sources outside the kit exercise the executable-relative stdlib fallback.
    [IO.File]::WriteAllText("$work\hello.pino", 'fn main { println("Hello, Pino!") }', $utf8)
    $source = @"
from STD::Search import tokenize
from STD::TUI import visible_len

fn main {
  val words = tokenize("PINO Kit")
  println(words:join("-"))
  println(visible_len(words[0]))
}
"@
    [IO.File]::WriteAllText("$work\std_smoke.pino", $source, $utf8)
    foreach ($key in 'PINO_STDLIB','PINO_RUNTIME','PINO_TCC','PINO_FAIL_ON_LEAK','USERPROFILE','HOME','PATH','TEMP','TMP') {
        $saved[$key] = [Environment]::GetEnvironmentVariable($key)
        [Environment]::SetEnvironmentVariable($key, $null)
    }
    $env:USERPROFILE = $env:HOME = $env:TEMP = $env:TMP = $work
    $env:PATH = "$env:SystemRoot\System32"
    $env:PINO_FAIL_ON_LEAK = '1'
    Push-Location $kit
    try {
        Invoke-KitCheck 'version' "pino $($manifest.version) (self-host)"
        Invoke-KitCheck ('run "{0}\hello.pino" --cc tcc --check-memory' -f $work) 'Hello, Pino!'
        Invoke-KitCheck ('run "{0}\std_smoke.pino" --cc tcc --check-memory' -f $work) ("pino-kit" + [char]10 + "4")
        Write-Host 'Offline kit passed with 0 leaks.'
    } finally { Pop-Location }
} finally {
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key, $saved[$key]) }
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}
