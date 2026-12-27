[CmdletBinding()]
param(
  [ValidateSet('tcc', 'gcc', 'ftlc')]
  [string]$Cc = 'tcc',
  [switch]$RunConformance,
  [switch]$KeepTemp
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$previousLeakSetting = $env:PINO_FAIL_ON_LEAK
$clock = [Diagnostics.Stopwatch]::StartNew()
$rows = New-Object System.Collections.ArrayList

function Invoke-BootstrapStep {
  param(
    [string]$Name, [string]$Program, [string[]]$Arguments, [string]$Binary = '',
    [string]$Expected = '', [string]$Pattern = '', [string]$InputLine = ''
  )

  Write-Host "==> $Name"
  $timer = [Diagnostics.Stopwatch]::StartNew()
  # Only smoke checks capture stdout. Always deliver EOF to native children.
  $process = New-Object Diagnostics.Process
  try {
    $process.StartInfo.FileName = $Program
    $process.StartInfo.WorkingDirectory = $root
    $process.StartInfo.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.RedirectStandardInput = $true
    $process.StartInfo.RedirectStandardOutput = $Expected -ne '' -or $Pattern -ne ''
    [void]$process.Start()
    if ($InputLine) { $process.StandardInput.WriteLine($InputLine) }
    $process.StandardInput.Close()
    if ($process.StartInfo.RedirectStandardOutput) {
      $actual = $process.StandardOutput.ReadToEnd().Replace("`r`n", "`n")
      if ($Expected) { Write-Host -NoNewline $actual }
    }
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) { throw "$Name failed with exit code $($process.ExitCode)." }
    if ($Expected -and $actual -cne $Expected) { throw "$Name produced unexpected output." }
    if ($Pattern -and $actual -cnotmatch $Pattern) { throw "$Name produced unexpected output: $actual" }
  } finally {
    $process.Dispose()
  }
  $bytes = if ($Binary) { (Get-Item -LiteralPath $Binary).Length } else { '-' }
  [void]$rows.Add([pscustomobject]@{ Step = $Name; Milliseconds = $timer.ElapsedMilliseconds; Bytes = $bytes })
}

$stage0 = (Get-Command pino -CommandType Application).Source
$tempRoot = [IO.Path]::GetTempPath()
$work = Join-Path $tempRoot ("pino-bootstrap-" + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $work
try {
  $env:PINO_FAIL_ON_LEAK = '1'
  $Cc = $Cc.ToLowerInvariant()
  $opt = if ($Cc -eq 'tcc') { 'low' } else { 'medium' }
  $native = @('--cc', $Cc, '--unity', '--check-memory')
  $build = @('build', 'self-host/main.pino', '--opt', $opt) + $native
  $one = Join-Path $work 'stage1.exe'
  $two = Join-Path $work 'stage2.exe'
  $three = Join-Path $work 'stage3.exe'
  $c2 = Join-Path $work 'stage2.c'
  $c3 = Join-Path $work 'stage3.c'

  Invoke-BootstrapStep 'Stage 0 version' $stage0 @('version')
  Invoke-BootstrapStep 'Stage 1' $stage0 @('build', 'self-host/main.pino', '--opt', 'low', '--check-memory', '-o', $one) $one
  Invoke-BootstrapStep "Stage 2 ($Cc)" $one ($build + @('--emit-c', $c2, '-o', $two)) $two
  Invoke-BootstrapStep "Stage 3 ($Cc)" $two ($build + @('--emit-c', $c3, '-o', $three)) $three
  $hash2 = (Get-FileHash -LiteralPath $c2 -Algorithm SHA256).Hash
  $hash3 = (Get-FileHash -LiteralPath $c3 -Algorithm SHA256).Hash
  Write-Host "stage2.c SHA-256 $hash2"
  Write-Host "stage3.c SHA-256 $hash3"
  if ($hash2 -ne $hash3) { throw 'Bootstrap failed. The generated C files differ.' }

  Invoke-BootstrapStep 'Stage 3 version' $three @('version')
  Invoke-BootstrapStep 'Stage 2 smoke' $two (@('run', 'conformance/tuples/order-literal.pino') + $native) -Expected "10`n20`n"
  $httpExpected = [IO.File]::ReadAllText((Join-Path $root 'conformance/stdlib-http/client.out')).Replace("`r`n", "`n")
  Invoke-BootstrapStep 'Stage 2 HTTP client' $two (@('run', 'conformance/stdlib-http/client.pino') + $native) -Expected $httpExpected
  $sample = 'conformance/tuples/order-literal.pino'
  Invoke-BootstrapStep 'Stage 2 help' $two @('help') -Pattern '(?s)^Usage: pino .*check .*fmt .*ir .*explain .*mcp '
  Invoke-BootstrapStep 'Stage 2 fmt --check' $two @('fmt', '--check', 'self-host')
  Invoke-BootstrapStep 'Stage 2 ir pre-rc' $two @('ir', $sample, '--pass', 'pre-rc') -Pattern '^pir rc=false '
  Invoke-BootstrapStep 'Stage 2 ir all' $two @('ir', $sample) -Pattern '^pir rc=true '
  Invoke-BootstrapStep 'Stage 2 explain' $two @('explain', 'PN3001') -Pattern 'undeclared'
  Invoke-BootstrapStep 'Stage 2 check --json' $two @('check', '--json', $sample) -Pattern '"ok":true'
  Invoke-BootstrapStep 'Stage 2 mcp ping' $two @('mcp') -InputLine '{"jsonrpc":"2.0","id":"probe","method":"ping"}' -Pattern '"result":\{\}'
  foreach ($suite in 'lexer', 'parser', 'checker', 'ir', 'codegen', 'formatter', 'mcp', 'lsp') {
    Invoke-BootstrapStep "Stage 2 $suite" $two (@('test', "self-host/test/$($suite)_test.pino", '--strict') + $native)
  }
  if ($RunConformance) {
    $runner = Join-Path $work 'conformance.exe'
    Invoke-BootstrapStep 'Stage 2 runner build' $two (@('build', 'self-host/test/conformance_runner.pino', '-o', $runner) + $native) $runner
    Invoke-BootstrapStep 'Native conformance' $runner @('--cc', $Cc)
  }
} finally {
  $env:PINO_FAIL_ON_LEAK = $previousLeakSetting
  if ((Split-Path -Parent (Resolve-Path -LiteralPath $work).Path) -eq $tempRoot.TrimEnd('\')) {
    if ($KeepTemp) {
      Write-Host "Kept bootstrap directory: $work"
    } else {
      Remove-Item -LiteralPath $work -Recurse -Force
    }
  } else {
    throw "Unexpected bootstrap directory '$work'."
  }
  $rows | Format-Table -AutoSize | Out-Host
  Write-Host "Total $($clock.ElapsedMilliseconds) ms"
}
