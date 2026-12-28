[CmdletBinding()]
param(
  [string]$MainRepo = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$WorktreeRoot = Split-Path -Parent $PSScriptRoot
Push-Location $WorktreeRoot
try {
  # Auto-detect the main checkout from git worktree list --porcelain (first entry is always the main repo).
  if ($MainRepo -eq '') {
    $lines = @(git worktree list --porcelain)
    if ($LASTEXITCODE -ne 0) {
      throw 'git worktree list --porcelain failed.'
    }
    foreach ($line in $lines) {
      if ($line -match '^worktree\s+(.+)$') {
        $MainRepo = $matches[1].Replace('/', '\')
        break
      }
    }
    if ($MainRepo -eq '') {
      throw 'Could not auto-detect the main checkout from git worktree list --porcelain.'
    }
  }

  $destToolingDir = Join-Path $WorktreeRoot 'tooling'
  $destTccDir = Join-Path $destToolingDir 'tcc'
  $destTccExe = Join-Path $destTccDir 'tcc.exe'
  $mainTccDir = Join-Path $MainRepo 'tooling\tcc'
  $userPinoDir = if (-not [string]::IsNullOrEmpty($env:USERPROFILE)) { Join-Path $env:USERPROFILE '.pino' } else { '' }
  $userToolingDir = if ($userPinoDir -ne '') { Join-Path $userPinoDir 'tooling' } else { '' }
  $userTccDir = if ($userToolingDir -ne '') { Join-Path $userToolingDir 'tcc' } else { '' }

  if (-not (Test-Path $destTccExe)) {
    $srcTccDir = ''
    if (Test-Path (Join-Path $mainTccDir 'tcc.exe')) {
      $srcTccDir = $mainTccDir
    } elseif ($userTccDir -ne '' -and (Test-Path (Join-Path $userTccDir 'tcc.exe'))) {
      $srcTccDir = $userTccDir
    } else {
      $checked = "'$mainTccDir\tcc.exe'"
      if ($userTccDir -ne '') {
        $checked = "$checked or '$userTccDir\tcc.exe'"
      }
      throw "Source TCC not found at $checked. Pass -MainRepo <path> or install TinyCC 0.9.27 in the main checkout or ~/.pino/tooling."
    }
    New-Item -ItemType Directory -Force -Path $destToolingDir | Out-Null
    Copy-Item -Path $srcTccDir -Destination $destTccDir -Recurse -Force
    Write-Host "Copied tooling\tcc from '$srcTccDir' to '$destTccDir'."
  } else {
    Write-Host "tooling\tcc\tcc.exe already present at '$destTccExe'."
  }

  $destFtlcExe = Join-Path $destToolingDir 'ftlc.exe'
  if (-not (Test-Path -LiteralPath $destFtlcExe)) {
    $ftlcCandidates = @((Join-Path $MainRepo 'tooling\ftlc.exe'))
    if ($userPinoDir -ne '') {
      $ftlcCandidates += (Join-Path $userPinoDir 'ftlc.exe')
      $ftlcCandidates += (Join-Path $userToolingDir 'ftlc\ftlc.exe')
    }
    foreach ($cand in $ftlcCandidates) {
      if (Test-Path -LiteralPath $cand -PathType Leaf) {
        New-Item -ItemType Directory -Force -Path $destToolingDir | Out-Null
        Copy-Item -LiteralPath $cand -Destination $destFtlcExe
        Write-Host "Copied tooling\ftlc.exe from '$cand' to '$destFtlcExe'."
        break
      }
    }
  }

  $srcFtlcDir = Join-Path $MainRepo 'tooling\ftlc'
  $destFtlcDir = Join-Path $destToolingDir 'ftlc'
  if ((Test-Path -LiteralPath $srcFtlcDir -PathType Container) -and (-not (Test-Path -LiteralPath $destFtlcDir))) {
    New-Item -ItemType Directory -Force -Path $destToolingDir | Out-Null
    Copy-Item -LiteralPath $srcFtlcDir -Destination $destFtlcDir -Recurse
    Write-Host "Copied tooling\ftlc from '$srcFtlcDir' to '$destFtlcDir'."
  }

  $srcBenchDataDir = Join-Path $MainRepo 'benchmarks\data'
  $destBenchDataDir = Join-Path $WorktreeRoot 'benchmarks\data'
  if ((Test-Path $srcBenchDataDir) -and (-not (Test-Path $destBenchDataDir))) {
    New-Item -ItemType Directory -Force -Path (Join-Path $WorktreeRoot 'benchmarks') | Out-Null
    Copy-Item -Path $srcBenchDataDir -Destination $destBenchDataDir -Recurse -Force
    Write-Host "Copied benchmarks\data from '$srcBenchDataDir' to '$destBenchDataDir'."
  } elseif (Test-Path $destBenchDataDir) {
    Write-Host "benchmarks\data already present at '$destBenchDataDir'."
  } else {
    Write-Host "benchmarks\data not found in main checkout ('$srcBenchDataDir'); skipping."
  }

  # Verify tcc.exe is runnable.
  Write-Host '==> Checking tcc.exe'
  cmd /c "`"$destTccExe`" -v < NUL"
  if ($LASTEXITCODE -ne 0) {
    throw "TCC verification failed with exit code $LASTEXITCODE."
  }

  # Prepend MSYS2 UCRT64 bin if present and missing from PATH.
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

  # Verify gcc is runnable.
  $gccCmd = Get-Command gcc -ErrorAction SilentlyContinue
  if ($null -eq $gccCmd) {
    throw 'gcc not found on PATH (and C:\msys64\ucrt64\bin was not found or missing gcc).'
  }
  Write-Host '==> Checking gcc'
  $gccLines = @(cmd /c "gcc --version < NUL")
  if ($LASTEXITCODE -ne 0) {
    throw "gcc verification failed with exit code $LASTEXITCODE."
  }
  $gccLines | Select-Object -First 1

  Write-Host 'Worktree setup complete: tooling\tcc\tcc.exe and gcc are ready.'
} finally {
  Pop-Location
}
