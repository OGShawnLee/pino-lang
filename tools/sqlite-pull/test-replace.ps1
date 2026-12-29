# Windows PowerShell 5.1. Keep this file ASCII so it works without a BOM.
$ErrorActionPreference = 'Stop'
$root = Join-Path ([IO.Path]::GetTempPath()) ("pino replace " + [guid]::NewGuid())
$code = Join-Path $PSScriptRoot 'replace.c'
$tcc = @("$PSScriptRoot\..\..\tooling\tcc\tcc.exe", "$HOME\.pino\tooling\tcc\tcc.exe") |
    Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (!$tcc) { $tcc = (Get-Command tcc.exe).Source }

function Invoke-Replacement([string]$Target, [string]$InputPath, [string]$Length, [bool]$Success) {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $exe
    $info.Arguments = '"{0}" "{1}" "{2}"' -f $Target, $InputPath, $Length
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $process.StandardInput.Close()
        $message = $process.StandardError.ReadToEnd()
        $process.WaitForExit()
        if (($process.ExitCode -eq 0) -ne $Success) {
            throw "Unexpected exit $($process.ExitCode) for $($info.Arguments) $message"
        }
        if ($Success -and $message) { throw "Unexpected diagnostic $message" }
        if (!$Success -and $message -notmatch '\Apino-atomic-replace: [^\r\n]+\r?\n\z') {
            throw "Expected a single diagnostic for $($info.Arguments)"
        }
    } finally { $process.Dispose() }
    if (Get-ChildItem -LiteralPath $root -Recurse -Force -Filter '*.tmp') {
        throw "Leftover sibling after $($info.Arguments)"
    }
    return $message
}

function Assert-Bytes([byte[]]$Expected) {
    $actual = [IO.File]::ReadAllBytes($dest)
    if ([Convert]::ToBase64String($actual) -cne [Convert]::ToBase64String($Expected)) {
        throw "Unexpected bytes in $dest"
    }
}

try {
    [void][IO.Directory]::CreateDirectory($root)
    foreach ($compiler in @('gcc.exe', $tcc)) {
        $name = [IO.Path]::GetFileNameWithoutExtension($compiler)
        $exe = Join-Path $root "$name.exe"
        $flags = @('-Wall', '-Werror')
        if ($name -eq 'gcc') { $flags += @('-O2', '-std=c99', '-pedantic-errors', '-Wextra') }
        & $compiler @flags $code -o $exe
        if ($LASTEXITCODE -ne 0) { throw "$name build failed" }

        $folder = Join-Path $root "$name schema $([char]0x96ea)"
        [void][IO.Directory]::CreateDirectory($folder)
        $dest = Join-Path $folder "schema $([char]0x03bb).sql"
        $source = Join-Path $root "input $([char]0x6c34).bin"
        [byte[]]$old = 0, 255, 13, 10, 128, 1
        [byte[]]$new = 1, 0, 42, 26
        [IO.File]::WriteAllBytes($source, $old)
        $null = Invoke-Replacement $dest $source $old.Length $true
        Assert-Bytes $old
        [IO.File]::WriteAllBytes($source, $new)
        # A second name for the old file detects accidental in-place writes.
        $aliasPath = Join-Path $folder 'original.sql'
        $null = New-Item -ItemType HardLink -Path $aliasPath -Target $dest
        $null = Invoke-Replacement $dest $source $new.Length $true
        Assert-Bytes $new
        if ([Convert]::ToBase64String([IO.File]::ReadAllBytes($aliasPath)) -cne
            [Convert]::ToBase64String($old)) { throw 'Overwrote the original in place' }

        [IO.File]::WriteAllBytes($source, $old)
        foreach ($bad in @('7', '5', '0', '16777217', '999999999999999', '-6', '+6', '6x', ' 6', '')) {
            $null = Invoke-Replacement $dest $source $bad $false
            Assert-Bytes $new
        }
        $lock = [IO.File]::Open($dest, 'Open', 'ReadWrite', [IO.FileShare]::None)
        try {
            $failure = Invoke-Replacement $dest $source 6 $false
            if ($failure -notmatch 'Cannot replace destination') { throw "Wrong lock failure $failure" }
        } finally { $lock.Dispose() }
        Assert-Bytes $new

        $missing = Join-Path $folder 'missing\schema.sql'
        $null = Invoke-Replacement $missing $source 6 $false
        if (Test-Path -LiteralPath (Split-Path $missing)) { throw 'Created missing parent' }
        $null = Invoke-Replacement $folder $source 6 $false
        $null = Invoke-Replacement $dest $missing 6 $false
        $null = Invoke-Replacement "$folder\..\$([IO.Path]::GetFileName($folder))\other.sql" $source 6 $false
        $null = Invoke-Replacement $dest "$folder\..\$([IO.Path]::GetFileName($source))" 6 $false
        $null = Invoke-Replacement '' $source 6 $false
        $null = Invoke-Replacement $dest '' 6 $false
        $null = Invoke-Replacement $dest 'NUL' 0 $false
        $null = Invoke-Replacement "$dest$([char]1)" $source 6 $false
        Assert-Bytes $new

        [IO.File]::WriteAllBytes($source, [byte[]]@())
        $null = Invoke-Replacement $dest $source 0 $true
        Assert-Bytes @()
        $large = New-Object byte[] 16777216
        $large[0] = 255
        $large[-1] = 128
        [IO.File]::WriteAllBytes($source, $large)
        $null = Invoke-Replacement $dest $source $large.Length $true
        Assert-Bytes $large
        Write-Host "$name passed all replacement and cleanup checks."
    }
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
}
