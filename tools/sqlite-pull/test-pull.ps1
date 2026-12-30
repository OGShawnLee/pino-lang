# Windows PowerShell 5.1. Keep the installed kit and the user's databases untouched.
$ErrorActionPreference = 'Stop'
$stage = "$env:USERPROFILE\.pino\pino.exe"
$tcc = "$env:USERPROFILE\.pino\tooling\tcc\tcc.exe"
$kit = Join-Path ([IO.Path]::GetTempPath()) ("pino pull " + [guid]::NewGuid())
$cli = "$kit\pino.exe"
$pull = "$kit\pino-sqlite-pull.exe"
$db = "$kit\sample + one.db"
$dest = "$kit\db\schema\schema.sql"
$oldLeak = $env:PINO_FAIL_ON_LEAK
$env:PINO_FAIL_ON_LEAK = '1'

function Invoke-Checked($Program, [string[]]$Params, [string]$Failure = '') {
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $Program
    $info.Arguments = ($Params | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $info.RedirectStandardOutput = $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $process.StandardInput.Close()
        $out = $process.StandardOutput.ReadToEndAsync()
        $err = $process.StandardError.ReadToEndAsync()
        $process.WaitForExit()
        $msg = $err.Result
        if ($msg -match 'warning|leak' -or $out.Result -match 'warning|leak') { throw "$msg $($out.Result)" }
        if ($Failure) {
            if (!$process.ExitCode -or $out.Result -or $msg.Trim() -notmatch $Failure) { throw "Expected $Failure from $Params. $msg $($out.Result)" }
            if ($Program -eq $pull -and $msg.Trim() -match '[\r\n]') { throw "Multiline diagnostic $msg" }
        } elseif ($process.ExitCode -or $msg) { throw "$Program $Params failed. $msg $($out.Result)" }
    } finally { $process.Dispose() }
}

function Invoke-Pull($File, $Failure = '') {
    $url = 'sqlite:///' + $File.Replace('\','/').Replace(' ','%20')
    # Include the CLI's .pino/tmp staging area in the cleanup assertion.
    $profilePath = $env:USERPROFILE
    try {
        $env:USERPROFILE = $kit
        Invoke-Checked $cli @('sql','pull',$url,'--dir',$kit) $Failure
    } finally { $env:USERPROFILE = $profilePath }
    if (Get-ChildItem -LiteralPath $kit -Recurse -Force -Filter '*.tmp') { throw 'Temporary file left behind' }
}

try {
    $null = New-Item -ItemType Directory -Path $kit
    Copy-Item -LiteralPath $stage -Destination $cli
    Invoke-Checked $stage @('build',"$PSScriptRoot\main.pino",'--cc','tcc','--check-memory','-o',$pull)
    Invoke-Checked $tcc @('-Wall','-Werror',"$PSScriptRoot\replace.c",'-o',"$kit\pino-atomic-replace.exe")
    @'
#include <sqlite3.h>
#include <stdio.h>
int main(int argc, char **argv) {
  sqlite3 *db = NULL;
  if (argc != 3 || sqlite3_libversion_number() != 3055000) return 1;
  if (sqlite3_open(argv[1], &db) != SQLITE_OK) return 2;
  int rc = sqlite3_exec(db, argv[2], NULL, NULL, NULL);
  if (rc) fprintf(stderr, "%s\n", sqlite3_errmsg(db));
  return sqlite3_close(db) || rc;
}
'@ | Set-Content -LiteralPath "$kit\fixture.c" -Encoding ASCII
    $fixture = "$kit\fixture.exe"
    $cache = "$env:USERPROFILE\.pino\cache\sqlite"
    Invoke-Checked (Get-Command gcc.exe).Source @('-Wall','-Wextra','-Werror','-I',$cache,"$kit\fixture.c","$cache\libpino_sqlite3.a",'-o',$fixture)
    Invoke-Checked $fixture @($db,"CREATE TABLE users(id INTEGER PRIMARY KEY AUTOINCREMENT, label TEXT NOT NULL DEFAULT 'a,b', score REAL, data BLOB)")
    Invoke-Checked $fixture @($db,'CREATE UNIQUE INDEX names ON users(label)')
    Invoke-Checked $fixture @($db,'CREATE TABLE links(a TEXT, b INTEGER, PRIMARY KEY(b,a), UNIQUE(a,b)) WITHOUT ROWID')
    Invoke-Checked $fixture @($db,'CREATE TABLE _pino_migrations(ignored NUMERIC)')
    $hash = (Get-FileHash -LiteralPath $db).Hash
    Invoke-Pull $db
    $expected = @'
-- pino:dialect sqlite
CREATE TABLE links (
  a TEXT NOT NULL,
  b INTEGER NOT NULL,
  PRIMARY KEY (b, a),
  UNIQUE (a, b)
);

CREATE TABLE users (
  id INTEGER NOT NULL,
  label TEXT NOT NULL DEFAULT 'a,b',
  score REAL,
  data BLOB,
  PRIMARY KEY (id),
  UNIQUE (label)
);
'@
    $expected = $expected.Replace("`r`n","`n") + "`n"
    if ([IO.File]::ReadAllText($dest) -cne $expected -or (Get-FileHash -LiteralPath $db).Hash -ne $hash) { throw "Unexpected pull $([IO.File]::ReadAllText($dest))" }
    # SQLITE-E6 disables query generation. Type-check a fixture model from the actual projected columns.
    Invoke-Checked $cli @('sql','gen','--dir',$kit) 'SQLite query generation is not available yet'
    $types = @{ INTEGER='int'; REAL='float'; TEXT='string'; BLOB='[]byte' }
    $model = foreach ($line in [IO.File]::ReadAllLines($dest)) {
        if ($line -match '^CREATE TABLE (\w+)') { "struct $($Matches[1].ToUpperInvariant()) {" }
        elseif ($line -match '^  (\w+) (INTEGER|REAL|TEXT|BLOB)( NOT NULL)?') {
            $type = $types[$Matches[2]]
            if (!$Matches[3]) { $type = "Option[$type]" }
            "  $($Matches[1]) $type"
        } elseif ($line -eq ');') { '}' }
    }
    $model | Set-Content -LiteralPath "$kit\model.pino" -Encoding ASCII
    Invoke-Checked $cli @('check',"$kit\model.pino")
    Invoke-Checked $fixture @($db,'ALTER TABLE users ADD COLUMN added TEXT')
    $lock = [IO.File]::Open($dest, 'Open', 'Read', [IO.FileShare]::Read)
    try { Invoke-Pull $db 'Cannot replace' } finally { $lock.Dispose() }
    if ([IO.File]::ReadAllText($dest) -cne $expected) { throw 'Locked output changed' }
    Invoke-Pull $db
    $expected = $expected.Replace("data BLOB,","data BLOB,`n  added TEXT,")
    if ([IO.File]::ReadAllText($dest) -cne $expected) { throw 'Replacement failed' }
    [IO.File]::WriteAllText("$kit\corrupt.db",'not a database')
    foreach ($bad in @('missing','corrupt','generated','view','trigger','partial','expression','nullable')) {
        $file = "$kit\$bad.db"
        $ddl = @{
            generated='CREATE TABLE t(x INTEGER, y INTEGER AS (x+1))'
            view='CREATE VIEW v AS SELECT 1 AS x'
            trigger='CREATE TRIGGER tr AFTER INSERT ON t BEGIN SELECT 1; END'
            partial='CREATE UNIQUE INDEX ix ON t(x) WHERE x IS NOT NULL'
            expression='CREATE UNIQUE INDEX ix ON t(lower(x))'
            nullable='CREATE TABLE t(x TEXT PRIMARY KEY)'
        }
        if ($bad -in 'trigger','partial','expression') { Invoke-Checked $fixture @($file,'CREATE TABLE t(x TEXT)') }
        if ($ddl[$bad]) { Invoke-Checked $fixture @($file,$ddl[$bad]) }
        $reason = @{
            missing='SQLite'; corrupt='Cannot read SQLite'; generated='Generated column'
            view='SQLite view'; trigger='SQLite trigger'; partial='partial index'
            expression='Unsupported SQLite declaration'; nullable='Nullable primary key'
        }
        Invoke-Checked $pull @($file) $reason[$bad]
        Invoke-Pull $file $reason[$bad]
        if ([IO.File]::ReadAllText($dest) -cne $expected) { throw "Output changed after $bad" }
    }
    if (Test-Path -LiteralPath "$kit\missing.db") { throw 'Created missing database' }
    Write-Host 'SQLite 3.55.0 pull, model check, replacement and failure checks passed.'
} finally {
    $env:PINO_FAIL_ON_LEAK = $oldLeak
    if (Test-Path -LiteralPath $kit) {
        $resolved = (Resolve-Path -LiteralPath $kit).Path
        if ($resolved -eq $kit -and (Split-Path $resolved -Parent) -eq [IO.Path]::GetTempPath().TrimEnd('\')) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
