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
#   service    : change the service before the next step: { startup = Manual |
#                Disabled | Automatic; status = Stopped | Running }
#   runtime    : none | baseline | bundled | present
#   agent      : running | installed | absent. `installed` is `running`
#                without the requirement that the service runs.
#   startup    : Automatic | Manual | Disabled - the service's start type
#   status     : Running | Stopped - the service's state
#   present    : files, relative to the install folder, that must exist
#   missing    : files, relative to the install folder, that must not
#   version    : text `nscp --version` must contain
#   notVersion : text it must not contain - an upgrade that never happened
#                still leaves a running agent
$ErrorActionPreference = 'Stop'
$scenario = Get-Content 'C:\work\scenario.json' -Raw | ConvertFrom-Json
$system = $scenario.system
$nscp = $scenario.agent
$installFolder = Split-Path $nscp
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
    Select-String -Pattern 'Return value 3|Error \d{4}|Visual C\+\+|Service state|MigrateFeatureStates' |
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
  } elseif ($step.service) {
    Write-Host "   $n. service: startup $($step.service.startup), status $($step.service.status)"
    # Stopped first: a disabled service cannot be stopped through Stop-Service
    # on every Windows, and one set to Running has to be startable.
    if ($step.service.status -eq 'Stopped') { Stop-Service -Name nscp -Force }
    if ($step.service.startup) { Set-Service -Name nscp -StartupType $step.service.startup }
    if ($step.service.status -eq 'Running') { Start-Service -Name nscp }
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

  if ($step.agent -eq 'absent') {
    if (Test-Path $nscp) { Fail "expected no agent, but $nscp exists" }
  } elseif ($step.agent -eq 'running' -or $step.agent -eq 'installed') {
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
      if ($step.agent -eq 'running') {
        $service = Get-Service -Name nscp -ErrorAction SilentlyContinue
        if (-not $service -or $service.Status -ne 'Running') {
          Fail "the nscp service is not running ($($service.Status))"
        }
      }
    }
  }

  if ($step.startup -or $step.status) {
    $service = Get-Service -Name nscp -ErrorAction SilentlyContinue
    if (-not $service) {
      Fail "expected the nscp service, but there is none"
    } else {
      Write-Host "      service: $($service.StartType), $($service.Status)"
      if ($step.startup -and "$($service.StartType)" -ne $step.startup) { Fail "expected start type $($step.startup), found $($service.StartType)" }
      if ($step.status -and "$($service.Status)" -ne $step.status) { Fail "expected the service to be $($step.status), found $($service.Status)" }
    }
  }

  foreach ($file in @($step.present | Where-Object { $_ })) {
    if (-not (Test-Path (Join-Path $installFolder $file))) { Fail "expected $file to be installed" }
  }
  foreach ($file in @($step.missing | Where-Object { $_ })) {
    if (Test-Path (Join-Path $installFolder $file)) { Fail "expected $file not to be installed" }
  }
}

if ($script:failed) { exit 1 }
exit 0
