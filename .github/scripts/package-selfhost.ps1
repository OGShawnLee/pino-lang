# Package an installed native compiler or build Stage 2 with a supplied Stage 1.
[CmdletBinding(DefaultParameterSetName = 'Installed')]
param(
    [Parameter(ParameterSetName = 'Installed')][string]$PinoExe = '',
    [Parameter(Mandatory, ParameterSetName = 'Build')][string]$BuildFromPino,
    [ValidateSet('tcc', 'gcc', 'ftlc')][string]$Compiler = 'tcc',
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9._-]*$')][string]$ArtifactName = 'pino-selfhost-windows-x64',
    [string]$OutputDir = '.',
    [string]$TccDir = ''
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot\..\..").Path
$utf8 = [Text.UTF8Encoding]::new($false)
if (!$TccDir) {
    $TccDir = "$repo\tooling\tcc"
    if (!(Test-Path "$TccDir\tcc.exe")) { $TccDir = "$env:USERPROFILE\.pino\tooling\tcc" }
}
$TccDir = (Resolve-Path -LiteralPath $TccDir).Path
if (!(Test-Path "$TccDir\tcc.exe" -PathType Leaf)) { throw "Missing $TccDir\tcc.exe" }
if ($BuildFromPino) {
    $BuildFromPino = (Resolve-Path -LiteralPath $BuildFromPino).Path
} elseif (!$PinoExe) {
    $PinoExe = "$env:USERPROFILE\.pino\pino.exe"
}
$output = (New-Item -ItemType Directory -Force -Path $OutputDir).FullName
$work = Join-Path ([IO.Path]::GetTempPath()) ("pino-package-" + [guid]::NewGuid())
$stage = "$work\$ArtifactName"
$binary = "$stage\pino.exe"
$archive = "$output\$ArtifactName.zip"
try {
    New-Item -ItemType Directory -Path "$stage\runtime-re", "$stage\tooling" | Out-Null
    Copy-Item -LiteralPath $TccDir -Destination "$stage\tooling\tcc" -Recurse
    foreach ($item in Get-ChildItem "$repo\runtime-re" -Exclude tests) {
        if ($item.PSIsContainer -or $item.Extension -in '.c', '.h', '.def') {
            Copy-Item -LiteralPath $item.FullName -Destination "$stage\runtime-re" -Recurse
        }
    }
    Copy-Item -LiteralPath "$repo\stdlib", "$repo\LICENSE", "$repo\THIRD_PARTY_NOTICES.md" -Destination $stage -Recurse
    Get-ChildItem "$stage\stdlib", "$stage\runtime-re" -Recurse -Force -File -Include .DS_Store, *.tmp, '*~' |
        Remove-Item -Force
    if (Test-Path "$stage\runtime-re\tests") { throw 'Runtime tests must not ship.' }

    Push-Location $repo
    try {
        $commit = cmd.exe /d /c 'git rev-parse HEAD < NUL'
        if ($LASTEXITCODE -ne 0) { throw 'Cannot identify source revision.' }
    } finally { Pop-Location }

    if (!$BuildFromPino) { Copy-Item -LiteralPath $PinoExe -Destination $binary }
    # Driver resolves the runtime and TinyCC from the working directory first.
    Push-Location $stage
    try {
        if ($BuildFromPino) {
            $opt = if ($Compiler -eq 'tcc') { 'low' } else { 'high' }
            $command = '""{0}" build "{1}\self-host\main.pino" --cc {2} --opt {3} --unity -o pino.exe < NUL"' -f $BuildFromPino, $repo, $Compiler, $opt
            cmd.exe /d /s /c $command
            if ($LASTEXITCODE -ne 0) { throw 'Stage 2 build failed.' }
        }
        $version = cmd.exe /d /c '.\pino.exe version < NUL'
        if ($LASTEXITCODE -ne 0 -or $version -notmatch '^pino (\S+) \(self-host\)') {
            throw "Expected a native self-host compiler, got '$version'."
        }
        $manifest = [ordered]@{
            schemaVersion = 1
            version = $Matches[1]
            commit = $commit
            target = $ArtifactName -replace '^pino-selfhost-', ''
            compiler = if ($BuildFromPino) { $Compiler } else { 'prebuilt' }
            binarySha256 = (Get-FileHash $binary -Algorithm SHA256).Hash.ToLowerInvariant()
            runtimeFiles = @(Get-ChildItem .\runtime-re -File -Recurse).Count
            stdlibModules = @(Get-ChildItem .\stdlib -Directory).Count
            fileCount = @(Get-ChildItem -File -Recurse -Force).Count + 1
        }
        $json = ($manifest | ConvertTo-Json -Compress)
        if (!(ConvertFrom-Json $json).runtimeFiles -or !$manifest.stdlibModules) { throw 'Incomplete kit.' }
        [IO.File]::WriteAllText("$stage\kit-manifest.json", $json + [char]10, $utf8)
    } finally { Pop-Location }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($stage, "$work\kit.zip", 'Optimal', $true)
    Copy-Item -LiteralPath "$work\kit.zip" -Destination $archive -Force
    $hash = (Get-FileHash $archive -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText("$archive.sha256", "$hash  $ArtifactName.zip" + [char]10, $utf8)
    Write-Host "Packaged $archive"
} finally {
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}
