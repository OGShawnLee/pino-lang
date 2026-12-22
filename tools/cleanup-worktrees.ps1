[CmdletBinding()]
param(
  [switch]$DryRun,
  [switch]$IncludeArchived
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
  $porcelain = @(git worktree list --porcelain)
  if ($LASTEXITCODE -ne 0) {
    throw 'git worktree list --porcelain failed.'
  }

  # Parse worktree records.
  $worktrees = @()
  $current = $null
  foreach ($line in $porcelain) {
    if ($line -match '^worktree\s+(.+)$') {
      if ($null -ne $current) {
        $worktrees += [PSCustomObject]$current
      }
      $current = @{
        Path = $matches[1].Replace('/', '\')
        Branch = ''
        Detached = $false
      }
    } elseif ($null -ne $current) {
      if ($line -match '^branch\s+refs/heads/(.+)$') {
        $current.Branch = $matches[1]
      } elseif ($line -eq 'detached') {
        $current.Detached = $true
      }
    }
  }
  if ($null -ne $current) {
    $worktrees += [PSCustomObject]$current
  }

  if ($worktrees.Count -eq 0) {
    Write-Host 'No worktrees found.'
    exit 0
  }

  # First entry in git worktree list --porcelain is the main checkout.
  $mainPath = $worktrees[0].Path
  $currentPath = (Get-Location).Path.TrimEnd('\')

  # Collect merged local branches relative to main (fallback to HEAD if main ref is missing).
  $targetRef = 'main'
  cmd /c "git rev-parse --verify --quiet main > NUL 2>&1 < NUL"
  if ($LASTEXITCODE -ne 0) {
    $targetRef = 'HEAD'
  }
  $mergedRaw = @(git branch --merged $targetRef --format='%(refname:short)')
  if ($LASTEXITCODE -ne 0) {
    throw "git branch --merged $targetRef failed."
  }
  $mergedBranches = @{}
  foreach ($b in $mergedRaw) {
    $name = $b.Trim()
    if ($name -ne '') {
      $mergedBranches[$name] = $true
    }
  }

  $removedCount = 0
  $skippedCount = 0

  for ($i = 0; $i -lt $worktrees.Count; $i++) {
    $wt = $worktrees[$i]
    $wtPath = $wt.Path.TrimEnd('\')
    $wtLabel = if ($wt.Branch -ne '') { $wt.Branch } else { '(detached)' }

    if ($wtPath -ieq $mainPath.TrimEnd('\')) {
      Write-Host "SKIP main checkout: $wtPath [$wtLabel]"
      $skippedCount++
      continue
    }

    if ($wtPath -ieq $currentPath) {
      Write-Host "SKIP current worktree: $wtPath [$wtLabel]"
      $skippedCount++
      continue
    }

    if (-not (Test-Path $wtPath)) {
      Write-Host "SKIP missing directory (will prune): $wtPath [$wtLabel]"
      $skippedCount++
      continue
    }

    $statusLines = @(git -C $wtPath status --porcelain)
    if ($LASTEXITCODE -ne 0) {
      Write-Host "SKIP (status error): $wtPath [$wtLabel]"
      $skippedCount++
      continue
    }
    if ($statusLines.Count -gt 0) {
      Write-Host "SKIP dirty ($($statusLines.Count) item(s)): $wtPath [$wtLabel]"
      $skippedCount++
      continue
    }

    $isMerged = ($wt.Branch -ne '') -and $mergedBranches.ContainsKey($wt.Branch)
    $isArchived = $IncludeArchived -and ($wt.Branch -like 'archive/*')

    if (-not ($isMerged -or $isArchived)) {
      Write-Host "SKIP unmerged: $wtPath [$wtLabel]"
      $skippedCount++
      continue
    }

    $reason = if ($isMerged) { 'merged' } else { 'archived' }
    if ($DryRun) {
      Write-Host "WOULD REMOVE ($reason): $wtPath [$wtLabel]"
      if ($isMerged) {
        Write-Host "WOULD DELETE BRANCH: $($wt.Branch)"
      }
    } else {
      Write-Host "REMOVE ($reason): $wtPath [$wtLabel]"
      git worktree remove $wtPath
      if ($LASTEXITCODE -ne 0) {
        throw "git worktree remove '$wtPath' failed with exit code $LASTEXITCODE."
      }
      if ($isMerged) {
        git branch -d $wt.Branch
        if ($LASTEXITCODE -ne 0) {
          throw "git branch -d '$($wt.Branch)' failed with exit code $LASTEXITCODE."
        }
      }
    }
    $removedCount++
  }

  if ($DryRun) {
    Write-Host "Dry run complete: $removedCount eligible for removal, $skippedCount skipped. (No changes made.)"
  } else {
    git worktree prune
    if ($LASTEXITCODE -ne 0) {
      throw "git worktree prune failed with exit code $LASTEXITCODE."
    }
    Write-Host "Cleanup complete: $removedCount removed, $skippedCount skipped."
  }
} finally {
  Pop-Location
}
