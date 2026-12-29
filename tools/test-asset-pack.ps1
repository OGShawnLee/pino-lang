# Windows PowerShell 5.1. Set TCC to override the bundled compiler location.
$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'asset-pack\main.c'
$gcc = (Get-Command gcc.exe).Source
$tcc = $env:TCC
if (!$tcc) {
    $common = git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir
    $tcc = @("$PSScriptRoot\..\tooling\tcc\tcc.exe",
             "$(Split-Path $common)\tooling\tcc\tcc.exe",
             "$HOME\.pino\tooling\tcc\tcc.exe") |
        Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (!$tcc) { $tcc = (Get-Command tcc.exe).Source }
}
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("asset pack " + [guid]::NewGuid())
$root = Join-Path $tmp web
$link = Join-Path $root junction
$out = Join-Path $tmp packed.c
$encoding = [Text.UTF8Encoding]::new($false)

function Invoke-Checked([string]$program, [string[]]$arguments, [string]$reject = '') {
    $process = [Diagnostics.Process]::new()
    try {
        $start = $process.StartInfo
        $start.FileName = $program
        $start.Arguments = ($arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
        $start.WorkingDirectory = $tmp
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.RedirectStandardInput = $true
        $start.RedirectStandardError = $true
        [void]$process.Start()
        $process.StandardInput.Close()
        $message = $process.StandardError.ReadToEnd()
        $process.WaitForExit()
        if ($reject) {
            if ($process.ExitCode -ne 1 -or $message -notmatch $reject) {
                throw "Expected '$reject' from $program $arguments. Got $($process.ExitCode) $message"
            }
        } elseif ($process.ExitCode -ne 0 -or $message) {
            throw "$program $arguments failed with $($process.ExitCode) $message"
        }
    } finally { $process.Dispose() }
}

function Write-Fixture([string]$path, [string]$value) {
    [IO.File]::WriteAllText($path, $value, $encoding)
}

try {
    [void][IO.Directory]::CreateDirectory("$root\assets\fonts")
    Write-Fixture "$root\index.html" '<html>'
    Write-Fixture "$root\assets\App.js" 'js'
    Write-Fixture "$root\assets\main.CSS" 'css'
    Write-Fixture "$root\assets\logo.svg" '<svg/>'
    Write-Fixture "$root\assets\fonts\font.woff2" 'font'
    Write-Fixture "$root\empty.txt" ''
    [IO.File]::WriteAllBytes("$root\data.bin", [byte[]](0,255,63,63,47,34,92,10))
    Write-Fixture "$tmp\smoke.c" @"
#include <string.h>
#include "packed.c"
static int matches(size_t i, const char *path, const char *mime, const void *data, size_t n)
{
    const pino_assets_entry *a = &pino_assets_entries[i];
    return !strcmp(a->path, path) && !strcmp(a->mime, mime) &&
           a->size == n && a->data && !memcmp(a->data, data, n);
}
int main(void)
{
    static const unsigned char raw[] = {0,255,63,63,47,34,92,10};
    return !(pino_assets_count == 7 &&
        matches(0, "/assets/App.js", "text/javascript", "js", 2) &&
        matches(1, "/assets/fonts/font.woff2", "font/woff2", "font", 4) &&
        matches(2, "/assets/logo.svg", "image/svg+xml", "<svg/>", 6) &&
        matches(3, "/assets/main.CSS", "text/css", "css", 3) &&
        matches(4, "/data.bin", "application/octet-stream", raw, sizeof raw) &&
        matches(5, "/empty.txt", "text/plain", "", 0) && !pino_assets_entries[5].data[0] &&
        matches(6, "/index.html", "text/html", "<html>", 6));
}
"@
    # Exercise the actual directory collision check even on case-insensitive NTFS.
    Write-Fixture "$tmp\collision.c" @"
#define main pack_main
#include "$($src.Replace('\','/'))"
#undef main
int main(void)
{
    char *names[] = {"app.js", "other", "App.js"};
    check_collisions(names, 3);
    return 0;
}
"@
    $reference = $null
    foreach ($cc in @($gcc, $tcc)) {
        $flags = @('-std=c99','-Wall','-Wextra','-Werror')
        if ($cc -eq $gcc) { $flags += @('-O2','-pedantic-errors') }
        $exe = "$tmp\pack.exe"
        Invoke-Checked $cc ($flags + @($src,'-o',$exe))
        Invoke-Checked $cc ($flags + @('collision.c','-o','collision.exe'))
        Invoke-Checked "$tmp\collision.exe" @() 'collide by case'
        foreach ($run in 1,2) {
            Invoke-Checked $exe @($root,$out)
            $bytes = [IO.File]::ReadAllBytes($out)
            $code = $encoding.GetString($bytes)
            if ($code.Contains($tmp) -or $code.Contains('??') -or $bytes -contains 13) {
                throw 'Unsafe or platform-dependent output.'
            }
            $actual = [Convert]::ToBase64String($bytes)
            if (!$reference) { $reference = $actual }
            if ($reference -cne $actual) { throw 'Packed C differs between runs or compilers.' }
        }
        Invoke-Checked $cc ($flags + @('smoke.c','-o','smoke.exe'))
        Invoke-Checked "$tmp\smoke.exe" @()
        Invoke-Checked $exe @($root,$out,'--prefix','web2','--max-files','7','--max-bytes','29')
        if (![IO.File]::ReadAllText($out).Contains('web2_entries')) { throw 'Wrong prefix.' }
        Invoke-Checked $exe @($root,$out,'--prefix','bad-name') 'prefix'
        Invoke-Checked $exe @($root,$out,'--max-files','6') 'max-files'
        Invoke-Checked $exe @($root,$out,'--max-bytes','28') 'max-bytes'
        Invoke-Checked $exe @($root,$out,'--max-bytes','134217729') 'Invalid limit'
        Invoke-Checked $exe @($root,$out,'--max-files','999999999999999999999') 'Invalid limit'
        Invoke-Checked $exe @("$root\assets",$out) 'Missing root index'
        Invoke-Checked $exe @("$root\index.html",$out) 'file type'
        Invoke-Checked $exe @("$root\assets\..",$out) 'traversal'
        Invoke-Checked $exe @("$root\.\assets",$out) 'traversal'
        $deep = $root + ('\a' * 33)
        [void][IO.Directory]::CreateDirectory($deep)
        Invoke-Checked $exe @($root,$out) 'too deep'
        [IO.Directory]::Delete("$root\a", $true)
        $large = [IO.File]::Create("$root\large.bin")
        try { $large.SetLength(16MB + 1) } finally { $large.Dispose() }
        Invoke-Checked $exe @($root,$out) '16 MiB'
        [IO.File]::Delete("$root\large.bin")
        Write-Fixture "$root\.hidden" 'hidden'
        Invoke-Checked $exe @($root,$out) 'Invalid dot'
        [IO.File]::Delete("$root\.hidden")
        [void](New-Item -ItemType Junction -Path $link -Target "$root\assets")
        try {
            Invoke-Checked $exe @($root,$out) 'reparse'
            Invoke-Checked $exe @($link,$out) 'reparse'
        } finally { [IO.Directory]::Delete($link) }
        Write-Host "PASS $cc - deterministic output, C verifier, limits, names and links"
    }
} finally {
    if ([IO.Directory]::Exists($link)) { [IO.Directory]::Delete($link) }
    if ([IO.Directory]::Exists($tmp)) { [IO.Directory]::Delete($tmp, $true) }
}
