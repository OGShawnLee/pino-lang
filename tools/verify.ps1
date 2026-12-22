[CmdletBinding()]
param(
  [switch]$CRuntime,
  [switch]$Gate,
  [switch]$Quick,
  [switch]$All,
  [string]$Filter = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not ($CRuntime -or $Gate -or $Quick -or $All)) {
  Write-Host 'Usage: .\tools\verify.ps1 [-CRuntime] [-Gate] [-Quick [-Filter <pattern>]] [-All]'
  Write-Host ''
  Write-Host 'Switches:'
  Write-Host '  -CRuntime            Check runtime-re/ encoding/LF, GCC 3-mode syntax, TCC -c, and 4x test_runtime.c modes.'
  Write-Host '  -Gate                Run dotnet format --verify-no-changes, dotnet build -warnaserror, and full dotnet test.'
  Write-Host '  -Quick [-Filter <p>] Run dotnet format --verify-no-changes, dotnet build -warnaserror, and filtered dotnet test.'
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

  function Invoke-CRuntimeVerify {
    Write-Host '--- C Runtime Verification ---'

    $runtimeFiles = @(Get-ChildItem -Path 'runtime-re' -File | Where-Object { $_.Extension -in @('.c', '.h') } | Sort-Object Name)
    $testFile = Get-Item -Path 'runtime-re\tests\test_runtime.c'
    $allFiles = @($runtimeFiles) + @($testFile)
    $cFiles = @($runtimeFiles | Where-Object { $_.Extension -eq '.c' })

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
    if (-not (Test-Path $tcc)) {
      throw "tooling\tcc\tcc.exe not found. Run .\tools\setup-worktree.ps1 first."
    }

    $gccCmd = Get-Command gcc -ErrorAction SilentlyContinue
    if ($null -eq $gccCmd) {
      throw 'gcc not found on PATH (and C:\msys64\ucrt64\bin was not found or did not contain gcc).'
    }

    $tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("pino-verify-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

    try {
      # 2. GCC 3-mode strict C99 syntax checks on every runtime-re/*.c.
      $modes = @(
        @{ Name = 'default'; Flag = '' },
        @{ Name = '-DPINO_DEBUG_RC'; Flag = '-DPINO_DEBUG_RC' },
        @{ Name = '-DPINO_STATS'; Flag = '-DPINO_STATS' }
      )
      foreach ($mode in $modes) {
        foreach ($cf in $cFiles) {
          $relC = "runtime-re/$($cf.Name)"
          $extra = if ($mode.Flag -ne '') { "$($mode.Flag) " } else { '' }
          Invoke-CmdClosedStdin -CommandLine "gcc -std=c99 -pedantic-errors -Wall -Wextra -Werror -fsyntax-only $extra-Iruntime-re `"$relC`"" -Description "GCC syntax check ($($mode.Name)): $relC"
        }
      }

      # 3. TCC -c compile check on every runtime-re/*.c.
      foreach ($cf in $cFiles) {
        $relC = "runtime-re/$($cf.Name)"
        $objOut = Join-Path $tmpDir "$($cf.BaseName).o"
        Invoke-CmdClosedStdin -CommandLine "`"$tcc`" -Iruntime-re -c `"$relC`" -o `"$objOut`"" -Description "TCC compile check: $relC"
      }

      # 4. Build and run runtime-re/tests/test_runtime.c in all 4 modes.
      $allCArgs = (@('runtime-re/tests/test_runtime.c') + ($cFiles | ForEach-Object { "runtime-re/$($_.Name)" })) -join ' '

      # Mode 1: TCC default
      $exe1 = Join-Path $tmpDir 'test_runtime_tcc.exe'
      Invoke-CmdClosedStdin -CommandLine "`"$tcc`" -Iruntime-re $allCArgs -o `"$exe1`"" -Description 'Build test_runtime (TCC default)'
      Invoke-CmdClosedStdin -CommandLine "`"$exe1`"" -Description 'Run test_runtime (TCC default)'

      # Mode 2: TCC -DPINO_DEBUG_RC with PINO_FAIL_ON_LEAK=1
      $exe2 = Join-Path $tmpDir 'test_runtime_tcc_debug.exe'
      Invoke-CmdClosedStdin -CommandLine "`"$tcc`" -DPINO_DEBUG_RC -Iruntime-re $allCArgs -o `"$exe2`"" -Description 'Build test_runtime (TCC -DPINO_DEBUG_RC)'
      $prevFailOnLeak = $env:PINO_FAIL_ON_LEAK
      try {
        $env:PINO_FAIL_ON_LEAK = '1'
        Invoke-CmdClosedStdin -CommandLine "`"$exe2`"" -Description 'Run test_runtime (TCC -DPINO_DEBUG_RC, PINO_FAIL_ON_LEAK=1)'
      } finally {
        if ($null -eq $prevFailOnLeak) {
          Remove-Item Env:PINO_FAIL_ON_LEAK -ErrorAction SilentlyContinue
        } else {
          $env:PINO_FAIL_ON_LEAK = $prevFailOnLeak
        }
      }

      # Mode 3: GCC -O2 -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPINO_DEBUG_RC with PINO_FAIL_ON_LEAK=1
      $exe3 = Join-Path $tmpDir 'test_runtime_gcc_debug.exe'
      Invoke-CmdClosedStdin -CommandLine "gcc -O2 -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPINO_DEBUG_RC -Iruntime-re $allCArgs -lm -o `"$exe3`"" -Description 'Build test_runtime (GCC -O2 -DPINO_DEBUG_RC)'
      $prevFailOnLeak = $env:PINO_FAIL_ON_LEAK
      try {
        $env:PINO_FAIL_ON_LEAK = '1'
        Invoke-CmdClosedStdin -CommandLine "`"$exe3`"" -Description 'Run test_runtime (GCC -O2 -DPINO_DEBUG_RC, PINO_FAIL_ON_LEAK=1)'
      } finally {
        if ($null -eq $prevFailOnLeak) {
          Remove-Item Env:PINO_FAIL_ON_LEAK -ErrorAction SilentlyContinue
        } else {
          $env:PINO_FAIL_ON_LEAK = $prevFailOnLeak
        }
      }

      # Mode 4: GCC -O3 -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPINO_STATS asserting allocs == frees
      $exe4 = Join-Path $tmpDir 'test_runtime_gcc_stats.exe'
      Invoke-CmdClosedStdin -CommandLine "gcc -O3 -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPINO_STATS -Iruntime-re $allCArgs -lm -o `"$exe4`"" -Description 'Build test_runtime (GCC -O3 -DPINO_STATS)'
      Write-Host '==> Run test_runtime (GCC -O3 -DPINO_STATS, assert allocs == frees)'
      $statsErr = Join-Path $tmpDir 'stats.err'
      cmd /c "`"$exe4`" < NUL 2> `"$statsErr`""
      if ($LASTEXITCODE -ne 0) {
        $errText = if (Test-Path $statsErr) { Get-Content $statsErr -Raw } else { '' }
        throw "test_runtime (GCC -O3 -DPINO_STATS) failed with exit code $LASTEXITCODE.`n$errText"
      }
      $statsText = Get-Content $statsErr -Raw
      Write-Host "    $($statsText.Trim())"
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

  function Invoke-DotNetGate {
    param([string]$TestFilter = '')
    Write-Host '--- .NET Verification ---'
    Invoke-CmdClosedStdin -CommandLine 'dotnet format pino-csharp-re/Pino.sln --verify-no-changes' -Description 'dotnet format --verify-no-changes'
    Invoke-CmdClosedStdin -CommandLine 'dotnet build pino-csharp-re/Pino.sln -warnaserror' -Description 'dotnet build -warnaserror'
    if ($TestFilter -ne '') {
      Invoke-CmdClosedStdin -CommandLine "dotnet test pino-csharp-re/Pino.sln --no-build --filter `"$TestFilter`"" -Description "dotnet test --no-build --filter $TestFilter"
    } else {
      Invoke-CmdClosedStdin -CommandLine 'dotnet test pino-csharp-re/Pino.sln --no-build' -Description 'dotnet test --no-build (full suite)'
    }
  }

  if ($All) {
    Invoke-CRuntimeVerify
    Invoke-DotNetGate
  } else {
    if ($CRuntime) {
      Invoke-CRuntimeVerify
    }
    if ($Gate) {
      Invoke-DotNetGate
    } elseif ($Quick) {
      Invoke-DotNetGate -TestFilter $Filter
    }
  }

  Write-Host 'All requested verification checks passed.'
} finally {
  Pop-Location
}
