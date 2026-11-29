# Runs INSIDE a clean Windows Server Core container, started by
# tests/msi/test-runtime.ps1. Executes one scenario (C:\work\scenario.json)
# against the MSIs in C:\work and exits non-zero when an expectation fails.
#
# A scenario is a list of steps. Each step does one thing and may then check:
#   install    : msiexec /i <msi> <args>          exit - expected exit code (default 0)
#   repair     : msiexec /fomus <msi> <args>
#   remove     : msiexec /x <msi>
#   redist     : run Microsoft's redistributable, and remember the runtime
#                version it leaves behind as the "baseline"
#   register   : write a redistributable's registration (Installed, Major,
#                Minor, Bld) into the registry without installing anything, to
#                stand in for a redistributable too old to download reliably
#   unregister : delete that registration, as if the redistributable had gone
#   runtime    : none | baseline | bundled | present
#   agent      : running | absent
#   version    : text `nscp --version` must contain
#   notVersion : text it must not contain - an upgrade that never happened
#                still leaves a running agent
$ErrorActionPreference = 'Stop'
$scenario = Get-Content 'C:\work\scenario.json' -Raw | ConvertFrom-Json
$system = $scenario.system
$nscp = $scenario.agent
# Where the redistributable registers itself; it writes both registry views.
$registrations = @(
  "HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\$($scenario.redistArch)",
  "HKLM:\SOFTWARE\WOW6432Node\Microsoft\VisualStudio\14.0\VC\Runtimes\$($scenario.redistArch)"
)
$script:baseline = $null
$script:failed = $false

function Fail($message) {
  Write-Host "   ! $message"
  $script:failed = $true
}

function Get-RuntimeVersion {
  $file = Join-Path $system 'vcruntime140.dll'
  if (-not (Test-Path $file)) { return $null }
  return ((Get-Item $file).VersionInfo.FileVersion -split ' ')[0]
}

function Show-InstallLog($log) {
  if (-not (Test-Path $log)) { return }
  Get-Content $log |
    Select-String -Pattern 'Return value 3|Error \d{4}|Visual C\+\+' |
    Select-Object -First 15 |
    ForEach-Object { Write-Host "      $($_.Line)" }
}

$n = 0
foreach ($step in $scenario.steps) {
  $n++
  $log = "C:\work\step-$n.log"
  $expectedExit = if ($null -ne $step.exit) { [int]$step.exit } else { 0 }
  $exit = $null

  if ($step.install) {
    $msiArgs = @('/i', "C:\work\$($step.install)", '/qn', '/l*v', $log) + @($step.args | Where-Object { $_ })
    Write-Host "   $n. msiexec $($msiArgs -join ' ')"
    $exit = (Start-Process msiexec.exe -ArgumentList $msiArgs -Wait -PassThru).ExitCode
  } elseif ($step.repair) {
    $msiArgs = @('/fomus', "C:\work\$($step.repair)", '/qn', '/l*v', $log) + @($step.args | Where-Object { $_ })
    Write-Host "   $n. msiexec $($msiArgs -join ' ')"
    $exit = (Start-Process msiexec.exe -ArgumentList $msiArgs -Wait -PassThru).ExitCode
  } elseif ($step.register) {
    $r = $step.register
    Write-Host "   $n. registering a redistributable: Installed=$($r.installed) version $($r.major).$($r.minor).$($r.build)"
    foreach ($key in $registrations) {
      New-Item $key -Force | Out-Null
      New-ItemProperty $key -Name Installed -PropertyType DWord -Value ([int]$r.installed) -Force | Out-Null
      New-ItemProperty $key -Name Major -PropertyType DWord -Value ([int]$r.major) -Force | Out-Null
      New-ItemProperty $key -Name Minor -PropertyType DWord -Value ([int]$r.minor) -Force | Out-Null
      New-ItemProperty $key -Name Bld -PropertyType DWord -Value ([int]$r.build) -Force | Out-Null
    }
  } elseif ($step.unregister) {
    Write-Host "   $n. removing the redistributable's registration"
    foreach ($key in $registrations) { Remove-Item $key -Recurse -Force -ErrorAction SilentlyContinue }
  } elseif ($step.remove) {
    $msiArgs = @('/x', "C:\work\$($step.remove)", '/qn', '/l*v', $log)
    Write-Host "   $n. msiexec $($msiArgs -join ' ')"
    $exit = (Start-Process msiexec.exe -ArgumentList $msiArgs -Wait -PassThru).ExitCode
  } elseif ($step.redist) {
    Write-Host "   $n. $($step.redist) /install /quiet /norestart"
    $exit = (Start-Process "C:\work\$($step.redist)" -ArgumentList '/install', '/quiet', '/norestart' -Wait -PassThru).ExitCode
    $script:baseline = Get-RuntimeVersion
    Write-Host "      baseline runtime: $script:baseline"
    if (-not $script:baseline) { Fail "the redistributable left no runtime behind" }
  }

  if ($null -ne $exit -and $exit -ne $expectedExit) {
    Fail "exit code $exit, expected $expectedExit"
    Show-InstallLog $log
  } elseif ($null -ne $exit) {
    Write-Host "      exit code $exit"
  }

  $runtime = Get-RuntimeVersion
  Write-Host "      runtime: $(if ($runtime) { $runtime } else { 'none' })"
  switch ($step.runtime) {
    'none'     { if ($runtime) { Fail "expected no runtime, found $runtime" } }
    'present'  { if (-not $runtime) { Fail "expected a runtime, found none" } }
    'baseline' { if ($runtime -ne $script:baseline) { Fail "expected the runtime to stay at $script:baseline, found $runtime" } }
    'bundled'  { if ($runtime -ne $scenario.bundled) { Fail "expected the bundled runtime $($scenario.bundled), found $runtime" } }
  }

  switch ($step.agent) {
    'absent' {
      if (Test-Path $nscp) { Fail "expected no agent, but $nscp exists" }
    }
    'running' {
      if (-not (Test-Path $nscp)) {
        Fail "expected the agent, but $nscp is missing"
      } else {
        $version = & $nscp --version
        Write-Host "      $version"
        if ($LASTEXITCODE -ne 0) { Fail "nscp --version exited with $LASTEXITCODE" }
        if ($step.version -and ("$version" -notmatch [regex]::Escape($step.version))) {
          Fail "expected version $($step.version)"
        }
        if ($step.notVersion -and ("$version" -match [regex]::Escape($step.notVersion))) {
          Fail "still version $($step.notVersion): the upgrade did not replace the agent"
        }
        $service = Get-Service -Name nscp -ErrorAction SilentlyContinue
        if (-not $service -or $service.Status -ne 'Running') {
          Fail "the nscp service is not running ($($service.Status))"
        }
      }
    }
  }
}

if ($script:failed) { exit 1 }
exit 0
