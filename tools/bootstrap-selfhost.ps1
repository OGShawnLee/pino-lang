[CmdletBinding()]
param(
  [ValidateSet('tcc', 'gcc', 'ftlc')]
  [string]$Cc = 'tcc',
  [switch]$RunConformance,
  [switch]$SmokeOnly,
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

function Invoke-Stage2Suites {
  param([string]$Compiler, [string[]]$NativeFlags)

  $suites = 'lexer', 'parser', 'checker', 'ir', 'codegen', 'codegen_cli', 'codegen_runtime', 'dirmod', 'formatter', 'mcp', 'lsp', 'stdlib06', 'concurrency', 'crypto_chan', 'bytes', 'json_serde', 'http_pool', 'rest', 'rest_middleware', 'mysql', 'redis', 'ws', 'jwt', 'env', 'log', 'cache', 'bitwise_tcp', 'sql_cli', 'tls', 'toml', 'csv', 's3', 'cli', 'metrics', 'webhook', 'workspace', 'postgres', 'sse', 'ai', 'jobs', 'gzip', 'math', 'stats', 'dataframe', 'tensor', 'optional_prune', 'native_deps'
  $suites += 'search', 'tui', 'template', 'validate', 'time', 'yaml', 'url', 'diff', 'obj_cache'
  $heavy = 'codegen_runtime', 'checker', 'codegen', 'dirmod', 'codegen_cli', 'sql_cli', 'ir', 'bitwise_tcp', 'concurrency', 'mysql', 'tls', 's3'
  $queue = $heavy + @($suites | Where-Object { $_ -notin $heavy })
  $limit = [Math]::Min([Math]::Max([Environment]::ProcessorCount, 1), 4)
  # Stage 3 and the live probes consume only the finished Stage 2 binary.
  # On FTLC reserve one slot for them while the longest suites start.
  # Keep the memory-heavy GCC bootstrap and single-core runs sequential.
  $overlap = $Cc -eq 'ftlc' -and $limit -gt 1
  if (-not $overlap) { Invoke-StageChecks }
  $running = @{}
  $results = @{}
  $next = 0
  Write-Host "==> Stage 2 test suites (up to $limit at once)"
  try {
    while ($next -lt $queue.Count -or $running.Count) {
      while ($next -lt $queue.Count -and $running.Count -lt $limit) {
        $suite = $queue[$next++]
        $proc = New-Object Diagnostics.Process
        $job = @{ Process = $proc; Timer = [Diagnostics.Stopwatch]::StartNew() }
        $running[$suite] = $job
        $proc.StartInfo.FileName = $Compiler
        $proc.StartInfo.WorkingDirectory = $root
        $testPath = switch ($suite) {
          'rest' { 'stdlib/REST/rest_test.pino' }
          'rest_middleware' { 'stdlib/REST/middleware_test.pino' }
          'mysql' { 'stdlib/MySQL/mysql_test.pino' }
          'redis' { 'stdlib/Redis/redis_test.pino' }
          'ws' { 'stdlib/WS/ws_test.pino' }
          'jwt' { 'stdlib/JWT/jwt_test.pino' }
          'env' { 'stdlib/Env/env_test.pino' }
          'log' { 'stdlib/Log/log_test.pino' }
          'cache' { 'stdlib/Cache/cache_test.pino' }
          'toml' { 'stdlib/TOML/toml_test.pino' }
          'csv' { 'stdlib/CSV/csv_test.pino' }
          's3' { 'stdlib/S3/s3_test.pino' }
          'cli' { 'stdlib/CLI/cli_test.pino' }
          'metrics' { 'stdlib/Metrics/metrics_test.pino' }
          'postgres' { 'stdlib/Postgres/postgres_test.pino' }
          'webhook' { 'stdlib/Webhook/webhook_test.pino' }
          'sse' { 'stdlib/SSE/sse_test.pino' }
          'ai' { 'stdlib/AI/ai_test.pino' }
          'jobs' { 'stdlib/Jobs/jobs_test.pino' }
          'gzip' { 'stdlib/GZIP/gzip_test.pino' }
          'math' { 'stdlib/Math/math_test.pino' }
          'stats' { 'stdlib/Stats/stats_test.pino' }
          'dataframe' { 'stdlib/DataFrame/dataframe_test.pino' }
          'tensor' { 'stdlib/Tensor/tensor_test.pino' }
          'search' { 'stdlib/Search/search_test.pino' }
          'tui' { 'stdlib/TUI/tui_test.pino' }
          'template' { 'stdlib/Template/template_test.pino' }
          'validate' { 'stdlib/Validate/validate_test.pino' }
          'time' { 'stdlib/Time/time_test.pino' }
          'yaml' { 'stdlib/YAML/yaml_test.pino' }
          'url' { 'stdlib/URL/url_test.pino' }
          'diff' { 'stdlib/Diff/diff_test.pino' }
          default { "self-host/test/$($suite)_test.pino" }
        }
        $proc.StartInfo.Arguments = (@('test', $testPath, '--strict') + $NativeFlags) -join ' '
        $proc.StartInfo.UseShellExecute = $false
        $proc.StartInfo.RedirectStandardInput = $true
        $proc.StartInfo.RedirectStandardOutput = $true
        $proc.StartInfo.RedirectStandardError = $true
        [void]$proc.Start()
        $proc.StandardInput.Close()
        $job.Stdout = $proc.StandardOutput.ReadToEndAsync()
        $job.Stderr = $proc.StandardError.ReadToEndAsync()
        if ($overlap -and $running.Count -eq ($limit - 1)) {
          $overlap = $false
          Invoke-StageChecks
        }
      }

      $active = $running.Count
      foreach ($suite in @($running.Keys)) {
        $job = $running[$suite]
        $proc = $job.Process
        if (-not $proc.HasExited) { continue }
        $proc.WaitForExit()
        $results[$suite] = @{
          Milliseconds = $job.Timer.ElapsedMilliseconds
          ExitCode = $proc.ExitCode
          Stdout = $job.Stdout.GetAwaiter().GetResult()
          Stderr = $job.Stderr.GetAwaiter().GetResult()
        }
        $running.Remove($suite)
        $proc.Dispose()
      }
      if ($running.Count -eq $active) {
        Start-Sleep -Milliseconds 15
      }
    }
  } finally {
    foreach ($job in $running.Values) {
      $proc = $job.Process
      try {
        if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }
      } catch [InvalidOperationException] {
        # Start failed or the process exited before Kill.
      } catch {
        Write-Warning "Could not stop Stage 2 process: $_"
      } finally {
        $proc.Dispose()
      }
    }
  }

  $failures = @()
  foreach ($suite in $suites) {
    $result = $results[$suite]
    Write-Host "==> Stage 2 $suite"
    if ($result.Stdout) { Write-Host -NoNewline $result.Stdout }
    if ($result.Stderr) { [Console]::Error.Write($result.Stderr) }
    [void]$rows.Add([pscustomobject]@{ Step = "Stage 2 $suite"; Milliseconds = $result.Milliseconds; Bytes = '-' })
    if ($result.ExitCode -ne 0) { $failures += "$suite (exit code $($result.ExitCode))" }
  }
  if ($failures.Count) { throw "Stage 2 suites failed: $($failures -join ', ')" }
}

function New-LspFrame {
  param([string]$Body)
  $utf8 = New-Object Text.UTF8Encoding($false)
  $bodyBytes = $utf8.GetBytes($Body)
  $headerBytes = $utf8.GetBytes("Content-Length: $($bodyBytes.Length)`r`n`r`n")
  $frame = New-Object byte[] ($headerBytes.Length + $bodyBytes.Length)
  [Buffer]::BlockCopy($headerBytes, 0, $frame, 0, $headerBytes.Length)
  [Buffer]::BlockCopy($bodyBytes, 0, $frame, $headerBytes.Length, $bodyBytes.Length)
  return ,$frame
}

function Read-LspFrames {
  param([byte[]]$Data)
  $utf8 = New-Object Text.UTF8Encoding($false)
  $frames = New-Object System.Collections.ArrayList
  $pos = 0
  while ($pos -lt $Data.Length) {
    $headerEnd = -1
    for ($i = $pos; $i + 3 -lt $Data.Length; $i++) {
      if ($Data[$i] -eq 13 -and $Data[$i + 1] -eq 10 -and $Data[$i + 2] -eq 13 -and $Data[$i + 3] -eq 10) {
        $headerEnd = $i
        break
      }
    }
    if ($headerEnd -lt 0) { throw 'Incomplete LSP response header.' }
    $header = $utf8.GetString($Data, $pos, $headerEnd - $pos)
    if ($header -notmatch '(?im)^Content-Length:\s*(\d+)\s*$') {
      throw "Invalid LSP response header: $header"
    }
    $len = [int]$Matches[1]
    $bodyStart = $headerEnd + 4
    if ($bodyStart + $len -gt $Data.Length) { throw 'Truncated LSP response body.' }
    $body = $utf8.GetString($Data, $bodyStart, $len)
    [void]$frames.Add(($body | ConvertFrom-Json))
    $pos = $bodyStart + $len
  }
  return $frames
}

function Invoke-LspStdioSmoke {
  param([string]$Binary, [string[]]$Arguments = @())
  Write-Host '==> Stage 2 LSP stdio smoke'
  $timer = [Diagnostics.Stopwatch]::StartNew()
  $uri = 'file:///project/main.pino'
  $source = "# " + [char]0x00E9 + [char]::ConvertFromUtf32(0x1F332) + "`nval   x=1`nfn main {`n  println(x)`n}`n"
  $sourceJson = $source | ConvertTo-Json -Compress
  $messages = @(
    '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{}}}',
    '{"jsonrpc":"2.0","method":"initialized","params":{}}',
    "{`"jsonrpc`":`"2.0`",`"method`":`"textDocument/didOpen`",`"params`":{`"textDocument`":{`"uri`":`"$uri`",`"text`":$sourceJson}}}",
    "{`"jsonrpc`":`"2.0`",`"id`":2,`"method`":`"textDocument/hover`",`"params`":{`"textDocument`":{`"uri`":`"$uri`"},`"position`":{`"line`":1,`"character`":6}}}",
    "{`"jsonrpc`":`"2.0`",`"id`":3,`"method`":`"textDocument/formatting`",`"params`":{`"textDocument`":{`"uri`":`"$uri`"}}}",
    "{`"jsonrpc`":`"2.0`",`"id`":4,`"method`":`"textDocument/completion`",`"params`":{`"textDocument`":{`"uri`":`"$uri`"},`"position`":{`"line`":3,`"character`":2}}}",
    '{"jsonrpc":"2.0","id":5,"method":"shutdown","params":{}}',
    '{"jsonrpc":"2.0","method":"exit","params":{}}'
  )
  $msIn = New-Object IO.MemoryStream
  foreach ($m in $messages) {
    $frame = New-LspFrame $m
    $msIn.Write($frame, 0, $frame.Length)
  }
  $payload = $msIn.ToArray()
  $msIn.Dispose()

  $process = New-Object Diagnostics.Process
  try {
    $process.StartInfo.FileName = $Binary
    $process.StartInfo.WorkingDirectory = $root
    if ($Arguments.Count -gt 0) {
      $process.StartInfo.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    }
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.RedirectStandardInput = $true
    $process.StartInfo.RedirectStandardOutput = $true
    [void]$process.Start()
    $process.StandardInput.BaseStream.Write($payload, 0, $payload.Length)
    $process.StandardInput.BaseStream.Flush()
    $process.StandardInput.BaseStream.Close()
    $msOut = New-Object IO.MemoryStream
    $process.StandardOutput.BaseStream.CopyTo($msOut)
    $process.WaitForExit()
    $rawOut = $msOut.ToArray()
    $msOut.Dispose()
    if ($process.ExitCode -ne 0) { throw "Stage 2 LSP stdio smoke failed with exit code $($process.ExitCode)." }
  } finally {
    $process.Dispose()
  }

  $frames = Read-LspFrames $rawOut
  if ($frames.Count -ne 6) { throw "Expected 6 LSP frames, got $($frames.Count)." }
  if ($frames[0].id -ne 1 -or $frames[0].result.serverInfo.name -ne 'pino-lsp') { throw 'Unexpected LSP initialize response.' }
  if ($frames[1].method -ne 'textDocument/publishDiagnostics' -or $frames[1].params.diagnostics.Count -ne 0) { throw 'Unexpected LSP diagnostics.' }
  if ($frames[2].id -ne 2 -or $frames[2].result.contents.value -notmatch 'val x int') { throw 'Unexpected LSP hover response.' }
  if ($frames[3].id -ne 3 -or $frames[3].result.Count -ne 1 -or $frames[3].result[0].newText -notmatch 'val x = 1') { throw 'Unexpected LSP formatting response.' }
  $labels = @($frames[4].result | ForEach-Object { $_.label })
  if ($frames[4].id -ne 4 -or ($labels -notcontains 'x')) { throw 'Unexpected LSP completion response.' }
  if ($frames[5].id -ne 5 -or $null -ne $frames[5].result) { throw 'Unexpected LSP shutdown response.' }
  [void]$rows.Add([pscustomobject]@{ Step = 'Stage 2 LSP stdio smoke'; Milliseconds = $timer.ElapsedMilliseconds; Bytes = $rawOut.Length })
}

function Invoke-JsonRestSmoke {
  param([string]$Compiler, [string[]]$NativeFlags, [string]$WorkDir)
  $probe = Join-Path $WorkDir 'json_rest.exe'
  Invoke-BootstrapStep 'Stage 2 JSON REST build' $Compiler (@('build', 'self-host/test/json_serde_test.pino', '-o', $probe) + $NativeFlags) $probe

  $picker = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
  $picker.Start()
  $port = ([Net.IPEndPoint]$picker.LocalEndpoint).Port
  $picker.Stop()
  $addr = "127.0.0.1:$port"
  $server = New-Object Diagnostics.Process
  try {
    $server.StartInfo.FileName = $probe
    $server.StartInfo.WorkingDirectory = $root
    $server.StartInfo.Arguments = $addr
    $server.StartInfo.UseShellExecute = $false
    $server.StartInfo.RedirectStandardInput = $true
    [void]$server.Start()
    $server.StandardInput.Close()
    for ($attempt = 0; $attempt -lt 40; $attempt++) {
      $client = New-Object Net.Sockets.TcpClient
      try {
        $client.Connect('127.0.0.1', $port)
        break
      } catch {
        if ($server.HasExited) { throw "JSON REST server exited early with code $($server.ExitCode)." }
        if ($attempt -eq 39) { throw 'JSON REST server did not start.' }
        Start-Sleep -Milliseconds 25
      } finally { $client.Dispose() }
    }
    Invoke-BootstrapStep 'Stage 2 JSON REST loopback' $probe @($addr, 'client') -Expected "REST JSON passed`n"
  } finally {
    if (-not $server.HasExited) { $server.Kill(); $server.WaitForExit() }
    $server.Dispose()
  }
}

function Invoke-HttpPoolSmoke {
  param([string]$Compiler, [string[]]$NativeFlags, [string]$WorkDir)
  $probe = Join-Path $WorkDir 'http_pool_probe.exe'
  Invoke-BootstrapStep 'Stage 2 HTTP pool build' $Compiler (@('build', 'self-host/test/http_pool_test.pino', '-o', $probe) + $NativeFlags) $probe

  foreach ($case in @(
    @{ Mode = 'pool'; Expected = "Pool drained`n" },
    @{ Mode = 'pool_with'; Expected = "Drained 24 events`n" }
  )) {
    $picker = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
    $picker.Start()
    $port = ([Net.IPEndPoint]$picker.LocalEndpoint).Port
    $picker.Stop()
    $addr = "127.0.0.1:$port"
    $stopFile = Join-Path $WorkDir "stop-$($case.Mode)-$port.flag"
    if (Test-Path -LiteralPath $stopFile) { Remove-Item -LiteralPath $stopFile -Force }
    $server = New-Object Diagnostics.Process
    $prevStop = $env:PINO_TEST_HTTP_STOP_FILE
    $clients = @()
    try {
      $env:PINO_TEST_HTTP_STOP_FILE = $stopFile
      $server.StartInfo.FileName = $probe
      $server.StartInfo.WorkingDirectory = $root
      $server.StartInfo.Arguments = "$($case.Mode) $addr"
      $server.StartInfo.UseShellExecute = $false
      $server.StartInfo.RedirectStandardInput = $true
      $server.StartInfo.RedirectStandardOutput = $true
      $server.StartInfo.RedirectStandardError = $true
      [void]$server.Start()
      $server.StandardInput.Close()
      $stdoutTask = $server.StandardOutput.ReadToEndAsync()
      $stderrTask = $server.StandardError.ReadToEndAsync()
      for ($attempt = 0; $attempt -lt 60; $attempt++) {
        $probeTcp = New-Object Net.Sockets.TcpClient
        try {
          $probeTcp.Connect('127.0.0.1', $port)
          break
        } catch {
          if ($server.HasExited) { throw "HTTP pool $($case.Mode) exited early ($($server.ExitCode)): $($stderrTask.GetAwaiter().GetResult())" }
          if ($attempt -eq 59) { throw "HTTP pool $($case.Mode) did not start." }
          Start-Sleep -Milliseconds 25
        } finally { $probeTcp.Dispose() }
      }
      $timer = [Diagnostics.Stopwatch]::StartNew()
      for ($c = 0; $c -lt 4; $c++) {
        $cp = New-Object Diagnostics.Process
        $cp.StartInfo.FileName = $probe
        $cp.StartInfo.WorkingDirectory = $root
        $cp.StartInfo.Arguments = "client $addr"
        $cp.StartInfo.UseShellExecute = $false
        $cp.StartInfo.RedirectStandardInput = $true
        $cp.StartInfo.RedirectStandardOutput = $true
        $cp.StartInfo.RedirectStandardError = $true
        [void]$cp.Start()
        $cp.StandardInput.Close()
        $clients += @{ Proc = $cp; Out = $cp.StandardOutput.ReadToEndAsync(); Err = $cp.StandardError.ReadToEndAsync() }
      }
      foreach ($entry in $clients) {
        $entry.Proc.WaitForExit()
        $cOut = $entry.Out.GetAwaiter().GetResult().Replace("`r`n", "`n")
        $cErr = $entry.Err.GetAwaiter().GetResult()
        if ($entry.Proc.ExitCode -ne 0 -or $cOut -cne "Client passed`n") {
          throw "HTTP pool client failed ($($entry.Proc.ExitCode)): $cOut $cErr"
        }
      }
      [IO.File]::WriteAllText($stopFile, 'stop')
      if (-not $server.WaitForExit(10000)) { throw "HTTP pool $($case.Mode) did not stop cleanly." }
      $sOut = $stdoutTask.GetAwaiter().GetResult().Replace("`r`n", "`n")
      $sErr = $stderrTask.GetAwaiter().GetResult()
      if ($server.ExitCode -ne 0 -or $sOut -cne $case.Expected) {
        throw "HTTP pool $($case.Mode) failed ($($server.ExitCode)): out='$sOut' err='$sErr'"
      }
      Write-Host "==> Stage 2 HTTP pool $($case.Mode) smoke"
      [void]$rows.Add([pscustomobject]@{ Step = "Stage 2 HTTP pool $($case.Mode) smoke"; Milliseconds = $timer.ElapsedMilliseconds; Bytes = '-' })
    } finally {
      $env:PINO_TEST_HTTP_STOP_FILE = $prevStop
      foreach ($entry in $clients) {
        if (-not $entry.Proc.HasExited) { $entry.Proc.Kill(); $entry.Proc.WaitForExit() }
        $entry.Proc.Dispose()
      }
      if (-not $server.HasExited) { $server.Kill(); $server.WaitForExit() }
      $server.Dispose()
      if (Test-Path -LiteralPath $stopFile) { Remove-Item -LiteralPath $stopFile -Force }
    }
  }
}

function Invoke-StdlibSmoke {
  param([string]$Compiler, [string]$WorkDir)

  # Keep the compiler and project in separate trees so only the executable
  # fallback can find the first module. Then shadow it in search order.
  $bin = Join-Path $WorkDir 'installed'
  $project = Join-Path $WorkDir 'project'
  $custom = Join-Path $WorkDir 'override'
  $installed = Join-Path $bin 'stdlib'
  $ancestor = Join-Path $project 'stdlib'
  $null = New-Item -ItemType Directory -Path $installed, $ancestor, $custom -Force
  $copy = Join-Path $bin 'pino.exe'
  Copy-Item -LiteralPath $Compiler -Destination $copy
  $entry = Join-Path $project 'main.pino'
  $previous = $env:PINO_STDLIB
  try {
    $env:PINO_STDLIB = $null
    foreach ($candidate in @($installed, $ancestor, $custom)) {
      $name = Split-Path -Leaf (Split-Path -Parent $candidate)
      if ($candidate -eq $custom) {
        $name = 'override'
        $env:PINO_STDLIB = $custom
      }
      [IO.File]::WriteAllText((Join-Path $candidate 'Probe.pino'), "module Probe`npub val $name = 1`n")
      [IO.File]::WriteAllText($entry, "from STD::Probe import $name`n")
      Invoke-BootstrapStep "Stage 2 STD $name" $copy @('check', $entry)
    }
  } finally {
    $env:PINO_STDLIB = $previous
  }
}

function Invoke-RestPoolSmoke {
  param([string]$Compiler, [string[]]$NativeFlags, [string]$WorkDir)
  $probe = Join-Path $WorkDir 'rest_pool_probe.exe'
  Invoke-BootstrapStep 'Stage 2 REST pool build' $Compiler (@('build', 'stdlib/REST/rest_test.pino', '-o', $probe) + $NativeFlags) $probe

  foreach ($case in @(
    @{ Mode = 'server'; Client = 'client'; ClientOut = "REST client passed`n"; Expected = "REST server drained`n" },
    @{ Mode = 'listen_with'; Client = 'event_client'; ClientOut = "Event client passed`n"; Expected = "REST events 8`n" }
  )) {
    $picker = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
    $picker.Start()
    $port = ([Net.IPEndPoint]$picker.LocalEndpoint).Port
    $picker.Stop()
    $addr = "127.0.0.1:$port"
    $stopFile = Join-Path $WorkDir "stop-rest-$($case.Mode)-$port.flag"
    if (Test-Path -LiteralPath $stopFile) { Remove-Item -LiteralPath $stopFile -Force }
    $server = New-Object Diagnostics.Process
    $prevStop = $env:PINO_TEST_HTTP_STOP_FILE
    $clients = @()
    try {
      $env:PINO_TEST_HTTP_STOP_FILE = $stopFile
      $server.StartInfo.FileName = $probe
      $server.StartInfo.WorkingDirectory = $root
      $server.StartInfo.Arguments = "$($case.Mode) $addr"
      $server.StartInfo.UseShellExecute = $false
      $server.StartInfo.RedirectStandardInput = $true
      $server.StartInfo.RedirectStandardOutput = $true
      $server.StartInfo.RedirectStandardError = $true
      [void]$server.Start()
      $server.StandardInput.Close()
      $stdoutTask = $server.StandardOutput.ReadToEndAsync()
      $stderrTask = $server.StandardError.ReadToEndAsync()
      for ($attempt = 0; $attempt -lt 60; $attempt++) {
        $probeTcp = New-Object Net.Sockets.TcpClient
        try {
          $probeTcp.Connect('127.0.0.1', $port)
          break
        } catch {
          if ($server.HasExited) { throw "REST pool $($case.Mode) exited early ($($server.ExitCode)): $($stderrTask.GetAwaiter().GetResult())" }
          if ($attempt -eq 59) { throw "REST pool $($case.Mode) did not start." }
          Start-Sleep -Milliseconds 25
        } finally { $probeTcp.Dispose() }
      }
      $timer = [Diagnostics.Stopwatch]::StartNew()
      for ($c = 0; $c -lt 4; $c++) {
        $cp = New-Object Diagnostics.Process
        $cp.StartInfo.FileName = $probe
        $cp.StartInfo.WorkingDirectory = $root
        $cp.StartInfo.Arguments = "$($case.Client) $addr"
        $cp.StartInfo.UseShellExecute = $false
        $cp.StartInfo.RedirectStandardInput = $true
        $cp.StartInfo.RedirectStandardOutput = $true
        $cp.StartInfo.RedirectStandardError = $true
        [void]$cp.Start()
        $cp.StandardInput.Close()
        $clients += @{ Proc = $cp; Out = $cp.StandardOutput.ReadToEndAsync(); Err = $cp.StandardError.ReadToEndAsync() }
      }
      foreach ($entry in $clients) {
        $entry.Proc.WaitForExit()
        $cOut = $entry.Out.GetAwaiter().GetResult().Replace("`r`n", "`n")
        $cErr = $entry.Err.GetAwaiter().GetResult()
        if ($entry.Proc.ExitCode -ne 0 -or $cOut -cne $case.ClientOut) {
          throw "REST pool client failed ($($entry.Proc.ExitCode)): $cOut $cErr"
        }
      }
      [IO.File]::WriteAllText($stopFile, 'stop')
      if (-not $server.WaitForExit(10000)) { throw "REST pool $($case.Mode) did not stop cleanly." }
      $sOut = $stdoutTask.GetAwaiter().GetResult().Replace("`r`n", "`n")
      $sErr = $stderrTask.GetAwaiter().GetResult()
      if ($server.ExitCode -ne 0 -or $sOut -cne $case.Expected) {
        throw "REST pool $($case.Mode) failed ($($server.ExitCode)): out='$sOut' err='$sErr'"
      }
      Write-Host "==> Stage 2 REST pool $($case.Mode) smoke"
      [void]$rows.Add([pscustomobject]@{ Step = "Stage 2 REST pool $($case.Mode) smoke"; Milliseconds = $timer.ElapsedMilliseconds; Bytes = '-' })
    } finally {
      $env:PINO_TEST_HTTP_STOP_FILE = $prevStop
      foreach ($entry in $clients) {
        if (-not $entry.Proc.HasExited) { $entry.Proc.Kill(); $entry.Proc.WaitForExit() }
        $entry.Proc.Dispose()
      }
      if (-not $server.HasExited) { $server.Kill(); $server.WaitForExit() }
      $server.Dispose()
      if (Test-Path -LiteralPath $stopFile) { Remove-Item -LiteralPath $stopFile -Force }
    }
  }
}

function Invoke-HttpServeSmoke {
  param([string]$Compiler, [string[]]$NativeFlags, [string]$WorkDir)
  Write-Host '==> Stage 2 HTTP loopback smoke'
  $timer = [Diagnostics.Stopwatch]::StartNew()
  $probeSrc = Join-Path $WorkDir 'http_serve_probe.pino'
  $probeExe = Join-Path $WorkDir 'http_serve_probe.exe'
  $probeCode = @'
fn main {
  val addr = args()[0]
  val prefix = "echo:"
  val _ = http_serve(addr, fn(req HTTPRequest) -> HTTPResponse {
    status: if req:target == "/empty" then 204 else 200,
    headers: if req:target == "/empty" then []HTTPHeader else [HTTPHeader { name: "x-method", value: req:method }],
    body: if req:target == "/empty" then "" else prefix + req:target + "|" + req:body
  })
}
'@
  [IO.File]::WriteAllText($probeSrc, $probeCode.Replace("`r`n", "`n"), (New-Object Text.UTF8Encoding($false)))
  Invoke-BootstrapStep 'Stage 2 HTTP probe build' $Compiler (@('build', $probeSrc, '-o', $probeExe) + $NativeFlags) $probeExe

  $picker = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
  $picker.Start()
  $port = ([Net.IPEndPoint]$picker.LocalEndpoint).Port
  $picker.Stop()
  $addr = "127.0.0.1:$port"

  $proc = New-Object Diagnostics.Process
  try {
    $proc.StartInfo.FileName = $probeExe
    $proc.StartInfo.WorkingDirectory = $root
    $proc.StartInfo.Arguments = "`"$addr`""
    $proc.StartInfo.UseShellExecute = $false
    $proc.StartInfo.RedirectStandardInput = $true
    [void]$proc.Start()
    $proc.StandardInput.Close()

    $sendRaw = {
      param([string]$Raw)
      $utf8 = New-Object Text.UTF8Encoding($false)
      $client = $null
      for ($try = 0; $try -lt 20; $try++) {
        try {
          $client = New-Object Net.Sockets.TcpClient
          $client.Connect('127.0.0.1', $port)
          break
        } catch {
          if ($client) { $client.Dispose(); $client = $null }
          if ($proc.HasExited) { throw "HTTP probe exited early with code $($proc.ExitCode)." }
          Start-Sleep -Milliseconds 25
        }
      }
      if (-not $client) { throw 'Could not connect to HTTP probe server.' }
      try {
        $stream = $client.GetStream()
        $stream.ReadTimeout = 5000
        $bytes = $utf8.GetBytes($Raw)
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush()
        $ms = New-Object IO.MemoryStream
        $buf = New-Object byte[] 4096
        while (($n = $stream.Read($buf, 0, $buf.Length)) -gt 0) { $ms.Write($buf, 0, $n) }
        return $utf8.GetString($ms.ToArray())
      } finally {
        $client.Dispose()
      }
    }

    $r1 = & $sendRaw "GET /hi?a=1 HTTP/1.1`r`nHost: $addr`r`n`r`n"
    if ($r1 -notmatch '^HTTP/1\.1 200 ' -or $r1 -notmatch '(?im)^x-method:\s*GET\r?$' -or -not $r1.EndsWith("`r`n`r`necho:/hi?a=1|")) {
      throw "Unexpected HTTP GET response: $r1"
    }
    $r2 = & $sendRaw "POST /post HTTP/1.1`r`nHost: $addr`r`nContent-Length: 5`r`n`r`nhello"
    if ($r2 -notmatch '^HTTP/1\.1 200 ' -or $r2 -notmatch '(?im)^x-method:\s*POST\r?$' -or -not $r2.EndsWith("`r`n`r`necho:/post|hello")) {
      throw "Unexpected HTTP POST response: $r2"
    }
    $r3 = & $sendRaw "GET /empty HTTP/1.1`r`nHost: $addr`r`n`r`n"
    if ($r3 -notmatch '^HTTP/1\.1 204 ') { throw "Unexpected HTTP 204 response: $r3" }
    $r4 = & $sendRaw "BAD REQUEST`r`n`r`n"
    if ($r4 -notmatch '^HTTP/1\.1 400 ') { throw "Unexpected HTTP 400 response: $r4" }
  } finally {
    if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }
    $proc.Dispose()
  }
  [void]$rows.Add([pscustomobject]@{ Step = 'Stage 2 HTTP loopback smoke'; Milliseconds = $timer.ElapsedMilliseconds; Bytes = '-' })
}

function Invoke-StageChecks {
  Invoke-BootstrapStep "Stage 3 ($Cc)" $two ($build + @('--emit-c', $c3, '-o', $three)) $three
  $hash2 = (Get-FileHash -LiteralPath $c2 -Algorithm SHA256).Hash
  $hash3 = (Get-FileHash -LiteralPath $c3 -Algorithm SHA256).Hash
  Write-Host "stage2.c SHA-256 $hash2"
  Write-Host "stage3.c SHA-256 $hash3"
  if ($hash2 -ne $hash3) { throw 'Bootstrap failed. The generated C files differ.' }

  Invoke-BootstrapStep 'Stage 3 version' $three @('version')
  Invoke-BootstrapStep 'Stage 2 smoke' $two (@('run', 'conformance/tuples/order-literal.pino') + $native) -Expected "10`n20`n"
  $httpExpected = [IO.File]::ReadAllText((Join-Path $root 'conformance/stdlib-http/client.out')).Replace("`r`n", "`n")
  # Until the shared fixture recognizes HTTPS, use a malformed host to
  # exercise the invalid-request path without attempting DNS resolution.
  $httpClient = Join-Path $work 'http_client.pino'
  $clientSource = [IO.File]::ReadAllText((Join-Path $root 'conformance/stdlib-http/client.pino'))
  [IO.File]::WriteAllText($httpClient, $clientSource.Replace('https://example.invalid', 'https://bad host'))
  Invoke-BootstrapStep 'Stage 2 HTTP client' $two (@('run', $httpClient) + $native) -Expected $httpExpected
  $httpServerExpected = [IO.File]::ReadAllText((Join-Path $root 'conformance/stdlib-http/server.out')).Replace("`r`n", "`n").TrimEnd("`n") + "`n"
  Invoke-BootstrapStep 'Stage 2 HTTP server' $two (@('run', 'conformance/stdlib-http/server.pino') + $native) -Expected $httpServerExpected
  $sample = 'conformance/tuples/order-literal.pino'
  Invoke-BootstrapStep 'Stage 2 help' $two @('help') -Pattern '(?s)^Usage: pino .*check .*fmt .*ir .*explain .*mcp .*lsp '
  Invoke-BootstrapStep 'Stage 2 fmt --check' $two @('fmt', '--check', 'self-host', 'stdlib', 'examples', 'benchmarks/rest')
  Invoke-BootstrapStep 'Stage 2 ir pre-rc' $two @('ir', $sample, '--pass', 'pre-rc') -Pattern '^pir rc=false '
  Invoke-BootstrapStep 'Stage 2 ir all' $two @('ir', $sample) -Pattern '^pir rc=true '
  Invoke-BootstrapStep 'Stage 2 explain' $two @('explain', 'PN3001') -Pattern 'undeclared'
  Invoke-BootstrapStep 'Stage 2 check --json' $two @('check', '--json', $sample) -Pattern '"ok":true'
  Invoke-BootstrapStep 'Stage 2 mcp ping' $two @('mcp') -InputLine '{"jsonrpc":"2.0","id":"probe","method":"ping"}' -Pattern '"result":\{\}'
  Invoke-LspStdioSmoke -Binary $two -Arguments @('lsp')
  Invoke-HttpServeSmoke -Compiler $two -NativeFlags $native -WorkDir $work
  Invoke-JsonRestSmoke -Compiler $two -NativeFlags $native -WorkDir $work
  Invoke-HttpPoolSmoke -Compiler $two -NativeFlags $native -WorkDir $work
  Invoke-StdlibSmoke -Compiler $two -WorkDir $work
  $receipt = Join-Path $work 'receipt_service.exe'
  Invoke-BootstrapStep 'Stage 2 receipt service build' $two (@('build', 'examples/rest/receipt_service.pino', '-o', $receipt) + $native) $receipt
  $bench = Join-Path $work 'bench_rest.exe'
  Invoke-BootstrapStep 'Stage 2 REST benchmark build' $two (@('build', 'benchmarks/rest/main.pino', '-o', $bench) + $native) $bench
  Invoke-RestPoolSmoke -Compiler $two -NativeFlags $native -WorkDir $work
}

$stage0 = (Get-Command pino -CommandType Application).Source
$pinoBase = if ($env:USERPROFILE) { $env:USERPROFILE } else { $env:HOME }
$pinoHome = if ($pinoBase) { Join-Path $pinoBase '.pino' } else { '' }
if ($pinoHome -and (Test-Path -LiteralPath $pinoHome -PathType Container)) {
  $tempRoot = Join-Path $pinoHome 'tmp'
  $null = New-Item -ItemType Directory -Path $tempRoot -Force
} else {
  $tempRoot = [IO.Path]::GetTempPath()
}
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
  if ($SmokeOnly) {
    Invoke-StageChecks
  } else {
    Invoke-Stage2Suites -Compiler $two -NativeFlags $native
  }
  if ($RunConformance -and -not $SmokeOnly) {
    $runner = Join-Path $work 'conformance.exe'
    Invoke-BootstrapStep 'Stage 2 runner build' $two (@('build', 'self-host/test/conformance_runner.pino', '-o', $runner) + $native) $runner
    Invoke-BootstrapStep 'Native conformance' $runner @('--cc', $Cc)
  }
} finally {
  $env:PINO_FAIL_ON_LEAK = $previousLeakSetting
  $expectedParent = [IO.Path]::GetFullPath($tempRoot).TrimEnd('\', '/')
  if ((Split-Path -Parent (Resolve-Path -LiteralPath $work).Path).TrimEnd('\', '/') -eq $expectedParent) {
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
