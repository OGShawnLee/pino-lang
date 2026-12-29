[CmdletBinding()]
param(
  [switch]$CRuntime,
  [string]$CRuntimeFilter = '',
  [switch]$Format,
  [switch]$ChangedOnly,
  [switch]$Gate,
  [switch]$Quick,
  [switch]$All,
  [string]$Filter = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not ($CRuntime -or ($CRuntimeFilter -ne '') -or $Format -or $Gate -or $Quick -or $All)) {
  Write-Host 'Usage: .\tools\verify.ps1 [-CRuntime] [-CRuntimeFilter <pattern>] [-Format [-ChangedOnly]] [-Gate [-ChangedOnly]] [-Quick [-Filter <pattern>]] [-All]'
  Write-Host ''
  Write-Host 'Switches:'
  Write-Host '  -CRuntime            Check runtime-re/ encoding/LF, GCC 8-mode syntax, TCC -c, and parallel 4x test_runtime.c modes.'
  Write-Host '  -CRuntimeFilter <p>  Fast C runtime iteration: syntax-check matching runtime-re/*.c files and run TCC default test_runtime only.'
  Write-Host '  -Format              Run dotnet format whitespace --verify-no-changes on pino-csharp-re/Pino.sln.'
  Write-Host '  -ChangedOnly         Scope -Format (or -Gate format step) to changed/untracked *.cs files under pino-csharp-re/.'
  Write-Host '  -Gate                Run dotnet format whitespace, dotnet build -warnaserror -m:1 -nr:false, build-server shutdown, and full dotnet vstest.'
  Write-Host '  -Quick [-Filter <p>] Skip format, build test project with -p:RunAnalyzers=false, and run filtered dotnet vstest (defaults to Category!=Slow).'
  Write-Host '  -All                 Run -CRuntime followed by -Gate.'
  exit 0
}

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
  # Prepend MSYS2 UCRT64 bin if present and not already on PATH.
  $MsysBin = 'C:\msys64\ucrt64\bin'
  if (Test-Path $MsysBin) {
    $pathParts = $env:PATH -split ';'
    $hasMsys = $false
    foreach ($p in $pathParts) {
      if ($p.TrimEnd('\') -ieq $MsysBin.TrimEnd('\')) {
        $hasMsys = $true
        break
      }
    }
    if (-not $hasMsys) {
      $env:PATH = "$MsysBin;$env:PATH"
    }
  }

  function Invoke-CmdClosedStdin {
    param(
      [Parameter(Mandatory = $true)][string]$CommandLine,
      [Parameter(Mandatory = $true)][string]$Description
    )
    Write-Host "==> $Description"
    cmd /c "$CommandLine < NUL"
    if ($LASTEXITCODE -ne 0) {
      throw "$Description failed with exit code $LASTEXITCODE."
    }
  }

  function Invoke-ParallelProcesses {
    param(
      [Parameter(Mandatory = $true)][object[]]$Jobs,
      [int]$MaxConcurrency = [Math]::Min([Math]::Max([Environment]::ProcessorCount, 1), 8),
      [string]$Label = 'compile check(s)',
      [switch]$ReturnResults
    )
    if ($Jobs.Count -eq 0) {
      if ($ReturnResults) { return @() }
      return
    }
    if ($MaxConcurrency -lt 1) {
      $MaxConcurrency = 1
    }

    Write-Host "==> Running $($Jobs.Count) $Label (concurrency=$MaxConcurrency)"
    $results = New-Object 'System.Collections.Generic.List[object]'
    $running = New-Object 'System.Collections.Generic.List[object]'
    $nextIndex = 0

    try {
      while ($nextIndex -lt $Jobs.Count -or $running.Count -gt 0) {
        while ($nextIndex -lt $Jobs.Count -and $running.Count -lt $MaxConcurrency) {
          $job = $Jobs[$nextIndex]
          $jobIdx = $nextIndex
          $nextIndex++

          $psi = New-Object System.Diagnostics.ProcessStartInfo
          $psi.FileName = $job.FileName
          $psi.Arguments = $job.Arguments
          $psi.WorkingDirectory = $RepoRoot
          $psi.UseShellExecute = $false
          $psi.CreateNoWindow = $true
          $psi.RedirectStandardInput = $true
          $psi.RedirectStandardOutput = $true
          $psi.RedirectStandardError = $true

          if ($null -ne $job.PSObject.Properties['EnvVars'] -and $null -ne $job.EnvVars) {
            foreach ($k in $job.EnvVars.Keys) {
              $psi.EnvironmentVariables[[string]$k] = [string]$job.EnvVars[$k]
            }
          }

          $proc = New-Object System.Diagnostics.Process
          $proc.StartInfo = $psi
          [void]$proc.Start()
          $proc.StandardInput.Close()

          $outTask = $proc.StandardOutput.ReadToEndAsync()
          $errTask = $proc.StandardError.ReadToEndAsync()

          [void]$running.Add([pscustomobject]@{
            Index = $jobIdx
            Description = $job.Description
            Process = $proc
            OutTask = $outTask
            ErrTask = $errTask
          })
        }

        if ($running.Count -eq 0) {
          continue
        }

        $completedAny = $false
        for ($i = $running.Count - 1; $i -ge 0; $i--) {
          $entry = $running[$i]
          if ($entry.Process.HasExited) {
            $entry.Process.WaitForExit()
            $stdout = $entry.OutTask.GetAwaiter().GetResult()
            $stderr = $entry.ErrTask.GetAwaiter().GetResult()
            $exitCode = $entry.Process.ExitCode
            $entry.Process.Dispose()
            [void]$results.Add([pscustomobject]@{
              Index = $entry.Index
              Description = $entry.Description
              ExitCode = $exitCode
              StdOut = $stdout
              StdErr = $stderr
            })
            $running.RemoveAt($i)
            $completedAny = $true
          }
        }

        if (-not $completedAny -and $running.Count -gt 0) {
          Start-Sleep -Milliseconds 15
        }
      }
    } finally {
      foreach ($entry in $running) {
        try {
          if (-not $entry.Process.HasExited) {
            $entry.Process.Kill()
          }
        } catch {
        }
        try {
          $entry.Process.Dispose()
        } catch {
        }
      }
    }

    $sorted = @($results | Sort-Object Index)
    $failures = @($sorted | Where-Object { $_.ExitCode -ne 0 })

    foreach ($res in $sorted) {
      if ($res.ExitCode -eq 0) {
        Write-Host "    OK: $($res.Description)"
        if ($res.StdOut.Length -gt 0) {
          Write-Host $res.StdOut.TrimEnd()
        }
        if ($res.StdErr.Length -gt 0) {
          Write-Host $res.StdErr.TrimEnd()
        }
      }
    }

    if ($failures.Count -gt 0) {
      $lines = New-Object 'System.Collections.Generic.List[string]'
      [void]$lines.Add("$($failures.Count) parallel $Label failed:")
      foreach ($f in $failures) {
        [void]$lines.Add("  FAILED (exit $($f.ExitCode)): $($f.Description)")
        if ($f.StdOut.Length -gt 0) {
          [void]$lines.Add("    stdout: $($f.StdOut.TrimEnd())")
        }
        if ($f.StdErr.Length -gt 0) {
          [void]$lines.Add("    stderr: $($f.StdErr.TrimEnd())")
        }
      }
      throw ($lines -join "`n")
    }

    if ($ReturnResults) {
      return ,$sorted
    }
  }

  function Invoke-CRuntimeVerify {
    param([string]$CFilter = '')
    $fastMode = ($CFilter -ne '')
    if ($fastMode) {
      Write-Host "--- C Runtime Fast Verification (filter='$CFilter') ---"
    } else {
      Write-Host '--- C Runtime Verification ---'
    }

    $runtimeFiles = @(Get-ChildItem -Path 'runtime-re' -File | Where-Object { $_.Extension -in @('.c', '.h', '.def') } | Sort-Object Name)
    $allFiles = @(Get-ChildItem -Path 'runtime-re' -Recurse -File | Where-Object { $_.Extension -in @('.c', '.h', '.def', '.inc') } | Sort-Object FullName)
    $cFiles = @($runtimeFiles | Where-Object { $_.Extension -eq '.c' })
    $checkCFiles = $cFiles
    if ($fastMode) {
      $checkCFiles = @($cFiles | Where-Object { $_.BaseName -like "*$CFilter*" })
      if ($checkCFiles.Count -eq 0) {
        throw "No runtime-re/*.c files matched -CRuntimeFilter '$CFilter'."
      }
    }

    # 1. UTF-8 without BOM and LF line endings check.
    Write-Host '==> Checking UTF-8 (no BOM) and LF line endings in runtime-re/'
    $strictUtf8 = New-Object System.Text.UTF8Encoding($false, $true)
    $eolOutput = @(git ls-files --eol -- 'runtime-re')
    if ($LASTEXITCODE -ne 0) {
      throw 'git ls-files --eol failed.'
    }
    $indexEolMap = @{}
    foreach ($line in $eolOutput) {
      if ($line -match '^i/(\S+)\s+w/(\S+)\s+attr/.*\t(.+)$') {
        $rel = $matches[3].Replace('/', '\')
        $indexEolMap[$rel] = $matches[1]
      }
    }

    foreach ($file in $allFiles) {
      $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
      if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) {
        throw "UTF-8 BOM detected in $($file.FullName)."
      }
      try {
        [void]$strictUtf8.GetString($bytes)
      } catch {
        throw "Invalid UTF-8 bytes in $($file.FullName): $($_.Exception.Message)"
      }

      $relPath = $file.FullName.Substring($RepoRoot.Length + 1)
      if ($indexEolMap.ContainsKey($relPath)) {
        $iEol = $indexEolMap[$relPath]
        if ($iEol -ne 'lf' -and $iEol -ne 'none') {
          throw "Non-LF line endings in git index for $relPath (i/$iEol)."
        }
      } else {
        for ($i = 0; $i -lt ($bytes.Length - 1); $i++) {
          if ($bytes[$i] -eq 13 -and $bytes[$i + 1] -eq 10) {
            throw "CRLF line endings detected in untracked file $relPath."
          }
        }
      }
    }
    Write-Host "    OK ($($allFiles.Count) files verified)."

    $tcc = Join-Path $RepoRoot 'tooling\tcc\tcc.exe'
    if (-not (Test-Path -LiteralPath $tcc -PathType Leaf) -and $env:USERPROFILE) {
      $tcc = Join-Path $env:USERPROFILE '.pino\tooling\tcc\tcc.exe'
    }
    if (-not (Test-Path -LiteralPath $tcc -PathType Leaf)) {
      throw "TCC not found in the worktree or user installation. Run .\tools\setup-worktree.ps1 first."
    }

    $gccCmd = Get-Command gcc -ErrorAction SilentlyContinue
    if ($null -eq $gccCmd) {
      throw 'gcc not found on PATH (and C:\msys64\ucrt64\bin was not found or did not contain gcc).'
    }

    $tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("pino-verify-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

    try {
      # 2 & 3. GCC strict C99 syntax checks + TCC -c compile checks in bounded parallel batches.
      $gccExe = $gccCmd.Source
      $modes = @(
        @{ Name = 'default'; Flag = '' },
        @{ Name = '-DPINO_DEBUG_RC'; Flag = '-DPINO_DEBUG_RC' },
        @{ Name = '-DPINO_STATS'; Flag = '-DPINO_STATS' },
        @{ Name = '-DPINO_THREADS'; Flag = '-DPINO_THREADS' },
        @{ Name = '-DPINO_TLS'; Flag = '-DPINO_TLS' },
        @{ Name = '-DPINO_NUMERIC'; Flag = '-DPINO_NUMERIC' },
        @{ Name = '-DPINO_SQLITE'; Flag = '-DPINO_SQLITE' },
        @{ Name = '-DPINO_WEBVIEW'; Flag = '-DPINO_WEBVIEW' }
      )
      $compileJobs = New-Object 'System.Collections.Generic.List[object]'
      foreach ($mode in $modes) {
        foreach ($cf in $checkCFiles) {
          $relC = "runtime-re/$($cf.Name)"
          $extra = if ($mode.Flag -ne '') { "$($mode.Flag) " } else { '' }
          [void]$compileJobs.Add([pscustomobject]@{
            FileName = $gccExe
            Arguments = "-std=c99 -pedantic-errors -Wall -Wextra -Werror -fsyntax-only $extra-Iruntime-re `"$relC`""
            Description = "GCC syntax check ($($mode.Name)): $relC"
          })
        }
      }
      $tccJobIdx = 0
      foreach ($cf in $checkCFiles) {
        $relC = "runtime-re/$($cf.Name)"
        $objOut = Join-Path $tmpDir "tcc_${tccJobIdx}_$($cf.BaseName).o"
        $tccJobIdx++
        [void]$compileJobs.Add([pscustomobject]@{
          FileName = $tcc
          Arguments = "-Iruntime-re -c `"$relC`" -o `"$objOut`""
          Description = "TCC compile check: $relC"
        })
        if ($cf.Name -in @('pino_numeric.c', 'pino_sqlite.c', 'pino_webview.c')) {
          $featureFlag = '-D' + $cf.BaseName.ToUpperInvariant()
          $featureOut = Join-Path $tmpDir "tcc_$($cf.BaseName)_enabled.o"
          [void]$compileJobs.Add([pscustomobject]@{
            FileName = $tcc
            Arguments = "$featureFlag -Iruntime-re -c `"$relC`" -o `"$featureOut`""
            Description = "TCC compile check ($featureFlag): $relC"
          })
        }
      }
      if (Test-Path 'runtime-re\pino_tls.c') {
        $tlsTargets = @('pino_tls.c', 'pino_http.c')
        if ($fastMode) {
          $tlsTargets = @($tlsTargets | Where-Object { ($_ -replace '\.c$', '') -like "*$CFilter*" })
        }
        foreach ($tlsCf in $tlsTargets) {
          $relC = "runtime-re/$tlsCf"
          $objOut = Join-Path $tmpDir "tcc_tls_${tccJobIdx}_$($tlsCf -replace '\.c$','').o"
          $tccJobIdx++
          [void]$compileJobs.Add([pscustomobject]@{
            FileName = $tcc
            Arguments = "-DPINO_TLS -Iruntime-re -c `"$relC`" -o `"$objOut`""
            Description = "TCC compile check (-DPINO_TLS): $relC"
          })
        }
      }
      Invoke-ParallelProcesses -Jobs $compileJobs.ToArray() -Label 'compile check(s)'

      # 4. Build and run runtime-re/tests/test_runtime.c (TCC default only when -CRuntimeFilter is set).
      $allCArgs = (@('runtime-re/tests/test_runtime.c') + ($cFiles | ForEach-Object { "runtime-re/$($_.Name)" })) -join ' '
      $testFlags = if (Test-Path 'runtime-re\pino_json.c') { '-DPINO_TEST_JSON ' } else { '' }
      $testFlags += '-DPINO_THREADS -DPINO_TEST_THREADS -DPINO_TEST_ENCODING '
      if (Test-Path 'runtime-re\pino_http.c') { $testFlags += '-DPINO_TEST_HTTP ' }
      if (Test-Path 'runtime-re\pino_tls.c') { $testFlags += '-DPINO_TLS -DPINO_TEST_TLS ' }
      if (Test-Path 'runtime-re\pino_numeric.c') { $testFlags += '-DPINO_NUMERIC -DPINO_TEST_NUMERIC ' }
      if (Test-Path 'runtime-re\pino_sqlite.c') { $testFlags += '-DPINO_SQLITE ' }
      if (Test-Path 'runtime-re\pino_webview.c') { $testFlags += '-DPINO_WEBVIEW ' }
      $tccLink = ''
      $gccLink = ''
      if (Test-Path 'runtime-re\pino_net.c') {
        $testFlags += '-DPINO_TEST_NET '
        $tccLink = ' "' + (Join-Path $RepoRoot 'runtime-re\ws2_32.def') + '"'
        $gccLink = ' -lws2_32'
      }

      $exe1 = Join-Path $tmpDir 'test_runtime_tcc.exe'
      if ($fastMode) {
        $fastBuild = @(
          [pscustomobject]@{
            FileName = $tcc
            Arguments = "${testFlags}-Iruntime-re $allCArgs$tccLink -o `"$exe1`""
            Description = 'Build test_runtime (TCC default, fast)'
          }
        )
        Invoke-ParallelProcesses -Jobs $fastBuild -MaxConcurrency 1 -Label 'test_runtime build(s)'
        $fastRun = @(
          [pscustomobject]@{
            FileName = $exe1
            Arguments = ''
            EnvVars = @{ PINO_FAIL_ON_LEAK = '1' }
            Description = 'Run test_runtime (TCC default, fast)'
          }
        )
        [void](Invoke-ParallelProcesses -Jobs $fastRun -MaxConcurrency 1 -Label 'test_runtime run(s)' -ReturnResults)
        Write-Host '    OK (fast mode; run full -CRuntime before committing).'
        return
      }
      $exe2 = Join-Path $tmpDir 'test_runtime_tcc_debug.exe'
      $exe3 = Join-Path $tmpDir 'test_runtime_gcc_debug.exe'
      $exe4 = Join-Path $tmpDir 'test_runtime_gcc_stats.exe'

      $buildJobs = @(
        [pscustomobject]@{
          FileName = $tcc
          Arguments = "${testFlags}-Iruntime-re $allCArgs$tccLink -o `"$exe1`""
          Description = 'Build test_runtime (TCC default)'
        },
        [pscustomobject]@{
          FileName = $tcc
          Arguments = "-DPINO_DEBUG_RC ${testFlags}-Iruntime-re $allCArgs$tccLink -o `"$exe2`""
          Description = 'Build test_runtime (TCC -DPINO_DEBUG_RC)'
        },
        [pscustomobject]@{
          FileName = $gccExe
          Arguments = "-O2 -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPINO_DEBUG_RC ${testFlags}-Iruntime-re $allCArgs -lm$gccLink -o `"$exe3`""
          Description = 'Build test_runtime (GCC -O2 -DPINO_DEBUG_RC)'
        },
        [pscustomobject]@{
          FileName = $gccExe
          Arguments = "-O3 -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPINO_STATS ${testFlags}-Iruntime-re $allCArgs -lm$gccLink -o `"$exe4`""
          Description = 'Build test_runtime (GCC -O3 -DPINO_STATS)'
        }
      )
      Invoke-ParallelProcesses -Jobs $buildJobs -MaxConcurrency 4 -Label 'test_runtime build(s)'

      $runJobs = @(
        [pscustomobject]@{
          FileName = $exe1
          Arguments = ''
          EnvVars = @{ PINO_FAIL_ON_LEAK = '1' }
          Description = 'Run test_runtime (TCC default)'
        },
        [pscustomobject]@{
          FileName = $exe2
          Arguments = ''
          EnvVars = @{ PINO_FAIL_ON_LEAK = '1' }
          Description = 'Run test_runtime (TCC -DPINO_DEBUG_RC, PINO_FAIL_ON_LEAK=1)'
        },
        [pscustomobject]@{
          FileName = $exe3
          Arguments = ''
          EnvVars = @{ PINO_FAIL_ON_LEAK = '1' }
          Description = 'Run test_runtime (GCC -O2 -DPINO_DEBUG_RC, PINO_FAIL_ON_LEAK=1)'
        },
        [pscustomobject]@{
          FileName = $exe4
          Arguments = ''
          EnvVars = @{ PINO_FAIL_ON_LEAK = '1' }
          Description = 'Run test_runtime (GCC -O3 -DPINO_STATS, assert allocs == frees)'
        }
      )
      $runResults = Invoke-ParallelProcesses -Jobs $runJobs -MaxConcurrency 4 -Label 'test_runtime run(s)' -ReturnResults
      $statsText = $runResults[3].StdErr
      if ($statsText -notmatch 'PINO_STATS\s+allocs=(\d+)\s+reallocs=(\d+)\s+frees=(\d+)') {
        throw "Did not find PINO_STATS summary line in stderr: $statsText"
      }
      $allocs = [int64]$matches[1]
      $frees = [int64]$matches[3]
      if ($allocs -ne $frees) {
        throw "PINO_STATS leak detected: allocs=$allocs != frees=$frees."
      }
      Write-Host "    OK (allocs=$allocs == frees=$frees)."
    } finally {
      if (Test-Path $tmpDir) {
        Remove-Item -Path $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
      }
    }
  }

  function Invoke-WithDotNetEnv {
    param(
      [Parameter(Mandatory = $true)][scriptblock]$ScriptBlock,
      [switch]$KeepServerGc
    )
    $prevGcServer = $env:DOTNET_gcServer
    $prevNoReuse = $env:MSBUILDDISABLENODEREUSE
    try {
      if ($KeepServerGc) {
        Remove-Item Env:DOTNET_gcServer -ErrorAction SilentlyContinue
      } else {
        $env:DOTNET_gcServer = '0'
      }
      $env:MSBUILDDISABLENODEREUSE = '1'
      & $ScriptBlock
    } finally {
      if ($null -eq $prevGcServer) {
        Remove-Item Env:DOTNET_gcServer -ErrorAction SilentlyContinue
      } else {
        $env:DOTNET_gcServer = $prevGcServer
      }
      if ($null -eq $prevNoReuse) {
        Remove-Item Env:MSBUILDDISABLENODEREUSE -ErrorAction SilentlyContinue
      } else {
        $env:MSBUILDDISABLENODEREUSE = $prevNoReuse
      }
    }
  }

  function Get-NoRestoreArg {
    $assetsPath = Join-Path $RepoRoot 'pino-csharp-re\Pino.Compiler.Tests\obj\project.assets.json'
    if (Test-Path $assetsPath) {
      return ' --no-restore'
    }
    return ''
  }

  function Get-ChangedCSharpFiles {
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
    $result = New-Object 'System.Collections.Generic.List[string]'

    $statusLines = @(git status --porcelain -uall -- pino-csharp-re)
    if ($LASTEXITCODE -ne 0) {
      throw 'git status --porcelain failed.'
    }
    foreach ($line in $statusLines) {
      if ($line.Length -lt 4) {
        continue
      }
      $entry = $line.Substring(3).Trim()
      if ($entry -match ' -> (.+)$') {
        $entry = $matches[1].Trim()
      }
      $entry = $entry.Trim('"').Replace('\', '/')
      if ($entry.EndsWith('.cs', [System.StringComparison]::OrdinalIgnoreCase) -and (Test-Path $entry)) {
        if ($seen.Add($entry)) {
          $result.Add($entry)
        }
      }
    }

    $diffLines = @(git diff --name-only -- pino-csharp-re)
    if ($LASTEXITCODE -ne 0) {
      throw 'git diff --name-only failed.'
    }
    foreach ($line in $diffLines) {
      $entry = $line.Trim().Trim('"').Replace('\', '/')
      if ($entry -eq '') {
        continue
      }
      if ($entry.EndsWith('.cs', [System.StringComparison]::OrdinalIgnoreCase) -and (Test-Path $entry)) {
        if ($seen.Add($entry)) {
          $result.Add($entry)
        }
      }
    }

    $sorted = @($result | Sort-Object)
    return ,$sorted
  }

  function Invoke-DotNetFormat {
    param([switch]$OnlyChanged)
    $noRestore = Get-NoRestoreArg
    if ($OnlyChanged) {
      $changedFiles = Get-ChangedCSharpFiles
      if ($changedFiles.Count -eq 0) {
        Write-Host '==> dotnet format whitespace (skipped: 0 changed .cs files under pino-csharp-re/)'
        return
      }
      $includeArgs = ($changedFiles | ForEach-Object { "`"$_`"" }) -join ' '
      Invoke-WithDotNetEnv {
        Invoke-CmdClosedStdin -CommandLine "dotnet format whitespace pino-csharp-re/Pino.sln$noRestore --verify-no-changes --include $includeArgs" -Description "dotnet format whitespace --verify-no-changes (--include $($changedFiles.Count) files)"
      }
    } else {
      Invoke-WithDotNetEnv {
        Invoke-CmdClosedStdin -CommandLine "dotnet format whitespace pino-csharp-re/Pino.sln$noRestore --verify-no-changes" -Description 'dotnet format whitespace --verify-no-changes'
      }
    }
  }

  function Invoke-DotNetGate {
    param([switch]$OnlyChanged)
    Write-Host '--- .NET Verification ---'
    Invoke-DotNetFormat -OnlyChanged:$OnlyChanged
    $noRestore = Get-NoRestoreArg
    Invoke-WithDotNetEnv -KeepServerGc {
      Invoke-CmdClosedStdin -CommandLine "dotnet build pino-csharp-re/Pino.sln -warnaserror -m:1 -nr:false$noRestore" -Description 'dotnet build -warnaserror -m:1 -nr:false'
      Invoke-CmdClosedStdin -CommandLine 'dotnet build-server shutdown' -Description 'dotnet build-server shutdown'
    }
    Invoke-WithDotNetEnv {
      $testDll = 'pino-csharp-re\Pino.Compiler.Tests\bin\Debug\net11.0\Pino.Compiler.Tests.dll'
      Invoke-CmdClosedStdin -CommandLine "dotnet vstest `"$testDll`"" -Description 'dotnet vstest (full suite)'
    }
  }

  function Invoke-DotNetQuick {
    param([string]$TestFilter = '')
    Write-Host '--- .NET Quick Verification ---'
    $noRestore = Get-NoRestoreArg
    Invoke-WithDotNetEnv -KeepServerGc {
      Invoke-CmdClosedStdin -CommandLine "dotnet build pino-csharp-re/Pino.Compiler.Tests/Pino.Compiler.Tests.csproj -m:1 -nr:false -p:RunAnalyzers=false$noRestore" -Description 'dotnet build Pino.Compiler.Tests -m:1 -nr:false -p:RunAnalyzers=false'
      Invoke-CmdClosedStdin -CommandLine 'dotnet build-server shutdown' -Description 'dotnet build-server shutdown'
    }
    Invoke-WithDotNetEnv {
      if ($TestFilter -ne '') {
        if ($TestFilter -match '[=~&|!]') {
          $effectiveFilter = $TestFilter
        } else {
          $effectiveFilter = "FullyQualifiedName~$TestFilter"
        }
      } else {
        $effectiveFilter = 'Category!=Slow'
      }
      $testDll = 'pino-csharp-re\Pino.Compiler.Tests\bin\Debug\net11.0\Pino.Compiler.Tests.dll'
      Invoke-CmdClosedStdin -CommandLine "dotnet vstest `"$testDll`" --TestCaseFilter:`"$effectiveFilter`"" -Description "dotnet vstest --TestCaseFilter:`"$effectiveFilter`""
    }
  }

  if ($All) {
    Invoke-CRuntimeVerify -CFilter $CRuntimeFilter
    Invoke-DotNetGate -OnlyChanged:$ChangedOnly
  } else {
    if ($CRuntime -or ($CRuntimeFilter -ne '')) {
      Invoke-CRuntimeVerify -CFilter $CRuntimeFilter
    }
    if ($Format -and -not $Gate) {
      Invoke-DotNetFormat -OnlyChanged:$ChangedOnly
    }
    if ($Gate) {
      Invoke-DotNetGate -OnlyChanged:$ChangedOnly
    } elseif ($Quick) {
      Invoke-DotNetQuick -TestFilter $Filter
    }
  }

  Write-Host 'All requested verification checks passed.'
} finally {
  Pop-Location
}
