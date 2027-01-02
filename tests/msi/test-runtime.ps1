# Installer tests that need a clean machine: what the installer does to the
# Visual C++ runtime (GitHub #1776), and what a real upgrade from a published
# release keeps of the installation it finds.
#
# The ordinary installer tests run on the build runner, which already has a
# newer Visual C++ runtime than any MSI carries - there, the installer never
# installs or replaces one, so nothing about the runtime can be observed. These
# run each scenario in a fresh Windows Server Core container instead: a machine
# with no Visual C++ runtime at all, which is what a real upgrade from a
# previous release needs too.
#
# The upgrade scenarios at the end use the same machinery for the same reason:
# the other installer tests simulate an upgrade by laying down configuration
# files, and what an upgrade keeps - the feature selection, the service's start
# type and state - only exists once a previous product is really installed.
#
# Needs Docker in Windows-container mode and a host that can run the
# servercore:ltsc2022 image (the windows-2022 runner).
param(
  [string]$Path = 'installers/installer-NSCP',
  # x64 or Win32: which MSI to test. A 32-bit agent uses the 32-bit runtime,
  # which lives in SysWOW64 and has a redistributable of its own.
  [ValidateSet('x64', 'Win32')]
  [string]$Platform = 'x64',
  # The release an upgrade is tested from: the last one whose MSI always
  # installed the runtime.
  [string]$PreviousVersion = '0.27.0',
  # The release the "upgrade keeps ..." scenarios start from. Its installer has
  # the VCRuntime feature, which the one above predates.
  [string]$UpgradeFromVersion = '0.30.2',
  [string]$Image = 'mcr.microsoft.com/windows/servercore:ltsc2022',
  [string]$Matches = ''
)
$ErrorActionPreference = 'Stop'

# The Docker engine is installed on the runner but is not always running when
# a job starts; one run failed every scenario with "failed to connect to the
# docker API". Start it and wait, and fail once, here, if it will not come up.
function Test-Docker {
  docker version --format '{{.Server.Os}}' 2>$null | Out-Null
  return $LASTEXITCODE -eq 0
}
if (-not (Test-Docker)) {
  Write-Host "* The Docker engine is not answering; starting the docker service"
  Start-Service docker -ErrorAction SilentlyContinue
  for ($attempt = 1; $attempt -le 30 -and -not (Test-Docker); $attempt++) { Start-Sleep -Seconds 2 }
  if (-not (Test-Docker)) { throw "The Docker engine is not running and could not be started" }
}

$msi = Get-ChildItem $Path -Filter "*-$Platform.msi" | Select-Object -First 1
if (-not $msi) { throw "No $Platform MSI found in $Path" }
if ($Platform -eq 'x64') {
  $redistArch = 'x64'
  $systemFolder = 'C:\Windows\System32'
  $agent = 'C:\Program Files\NSClient++\nscp.exe'
} else {
  $redistArch = 'x86'
  $systemFolder = 'C:\Windows\SysWOW64'
  $agent = 'C:\Program Files (x86)\NSClient++\nscp.exe'
}
Write-Host "* Using MSI file: $($msi.FullName)"

$work = Join-Path ([IO.Path]::GetTempPath()) "nscp-runtime-test"
Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $work | Out-Null
Copy-Item $msi.FullName (Join-Path $work 'new.msi')
Copy-Item (Join-Path $PSScriptRoot 'runtime\in-container.ps1') $work

function Get-File($url, $target) {
  for ($attempt = 1; $attempt -le 4; $attempt++) {
    curl.exe -sSL --fail -o $target $url
    if ($LASTEXITCODE -eq 0) { return }
    Start-Sleep -Seconds (5 * $attempt)
  }
  throw "Could not download $url"
}
Write-Host "* Downloading the $PreviousVersion MSI to upgrade from"
Get-File "https://github.com/mickem/nscp/releases/download/$PreviousVersion/NSCP-$PreviousVersion-$Platform.msi" (Join-Path $work 'previous.msi')
Write-Host "* Downloading the $UpgradeFromVersion MSI for the upgrade scenarios"
Get-File "https://github.com/mickem/nscp/releases/download/$UpgradeFromVersion/NSCP-$UpgradeFromVersion-$Platform.msi" (Join-Path $work 'from.msi')
# The Visual Studio 2019 redistributable: a runtime that is sufficient for the
# agent and older than the one the MSI bundles, standing in for the runtime
# some other software on the host depends on.
Write-Host "* Downloading an older Microsoft Visual C++ Redistributable"
Get-File "https://aka.ms/vs/16/release/vc_redist.$redistArch.exe" (Join-Path $work 'redist.exe')
# And the Visual Studio 2017 one: 14.16, the oldest runtime the agent runs on
# and so the oldest the installer accepts in place of its own.
Write-Host "* Downloading the oldest supported Microsoft Visual C++ Redistributable"
Get-File "https://aka.ms/vs/15/release/vc_redist.$redistArch.exe" (Join-Path $work 'redist-min.exe')
# And the current one, for the host whose runtime an earlier NSClient++ already
# raised: there the operator has to bring the redistributable up to the runtime
# on disk before the runtime can be left out.
Write-Host "* Downloading the current Microsoft Visual C++ Redistributable"
Get-File "https://aka.ms/vs/17/release/vc_redist.$redistArch.exe" (Join-Path $work 'redist-current.exe')

# The version of the runtime an MSI carries, read the way the installation
# docs tell an operator to: extract the package with an administrative install
# and look at the file. No Windows Installer scripting involved.
function Get-BundledRuntime([string]$file) {
  $extracted = Join-Path $work 'extracted'
  $run = Start-Process msiexec.exe -ArgumentList '/a', "`"$file`"", '/qn', "TARGETDIR=`"$extracted`"" -Wait -PassThru
  if ($run.ExitCode -ne 0) { throw "msiexec /a exited with $($run.ExitCode)" }
  $dll = Get-ChildItem $extracted -Recurse -Filter 'vcruntime140.dll' | Select-Object -First 1
  $version = if ($dll) { ($dll.VersionInfo.FileVersion -split ' ')[0] } else { $null }
  Remove-Item $extracted -Recurse -Force -ErrorAction SilentlyContinue
  return $version
}
$bundled = Get-BundledRuntime (Join-Path $work 'new.msi')
if (-not $bundled) { throw "The MSI carries no vcruntime140.dll" }
$redist = ((Get-Item (Join-Path $work 'redist.exe')).VersionInfo.FileVersion -split ' ')[0]
Write-Host "* The MSI bundles Visual C++ runtime $bundled; the older redistributable is $redist"
if ([version]$redist -ge [version]$bundled) {
  throw "The stand-in redistributable ($redist) is not older than the bundled runtime ($bundled), so the scenarios would prove nothing"
}
$redistMin = [version]((Get-Item (Join-Path $work 'redist-min.exe')).VersionInfo.FileVersion -split ' ')[0]
Write-Host "* The oldest supported redistributable is $redistMin"
if ($redistMin.Major -ne 14 -or $redistMin.Minor -ne 16) {
  throw "Expected the Visual Studio 2017 redistributable to be 14.16, the installer's minimum; got $redistMin"
}
$redistCurrent = ((Get-Item (Join-Path $work 'redist-current.exe')).VersionInfo.FileVersion -split ' ')[0]
Write-Host "* The current redistributable is $redistCurrent"
if ([version]$redistCurrent -lt [version]$bundled) {
  throw "The current redistributable ($redistCurrent) is older than the bundled runtime ($bundled); the upgrade scenarios need one at least as new"
}

$deselect = @('ADDLOCAL=ALL', 'REMOVE=VCRuntime')
# What the PythonScript feature installs, and a module of a feature nobody
# deselects, to tell "the feature is gone" from "the install is broken".
$python = @('modules\PythonScript.dll')
$checks = @('modules\CheckDisk.dll')
$withoutPython = @('ADDLOCAL=ALL', 'REMOVE=PythonScript')
$scenarios = [ordered]@{
  'clean machine, default install' = @(
    @{ install = 'new.msi'; runtime = 'bundled'; agent = 'running'; startup = 'Automatic'; present = $python }
    @{ remove = 'new.msi'; runtime = 'none'; agent = 'absent' }
  )
  'clean machine, runtime deselected: refused' = @(
    @{ install = 'new.msi'; args = $deselect; exit = 1603; runtime = 'none'; agent = 'absent' }
  )
  'older runtime present, runtime deselected: left alone' = @(
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'baseline'; agent = 'running' }
    @{ remove = 'new.msi'; runtime = 'baseline'; agent = 'absent' }
  )
  'older runtime present, default install: replaced' = @(
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; runtime = 'bundled'; agent = 'running' }
    @{ remove = 'new.msi'; runtime = 'present'; agent = 'absent' }
  )
  # Nothing is asserted about the runtime here: the operator took
  # responsibility for it. Only that the override lets the install through.
  'upgrade, runtime deselected, check overridden' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; args = ($deselect + 'SKIP_VCRUNTIME_CHECK=1') }
  )
  'default install, then removing only the runtime: refused' = @(
    @{ install = 'new.msi'; runtime = 'bundled'; agent = 'running' }
    @{ install = 'new.msi'; args = @('REMOVE=VCRuntime'); exit = 1603; runtime = 'bundled'; agent = 'running' }
  )
  # Every 14.x redistributable since Visual Studio 2015 registers under the
  # same key, and the agent needs 14.16. The registration is written by hand:
  # the check reads nothing else, and a 2015 package is not something to
  # depend on downloading.
  'a redistributable older than 14.16 registered, runtime deselected: refused' = @(
    @{ register = @{ installed = 1; major = 14; minor = 0; build = 24215 } }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; agent = 'absent' }
  )
  # The key outlives an uninstall of the redistributable, with Installed = 0.
  'an uninstalled redistributable still registered, runtime deselected: refused' = @(
    @{ register = @{ installed = 0; major = 14; minor = 29; build = 30157 } }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; agent = 'absent' }
  )
  'oldest supported redistributable present, runtime deselected: left alone' = @(
    @{ redist = 'redist-min.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'baseline'; agent = 'running' }
    @{ remove = 'new.msi'; runtime = 'baseline'; agent = 'absent' }
  )
  'a product installed without the runtime can be repaired' = @(
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'baseline'; agent = 'running' }
    @{ repair = 'new.msi'; runtime = 'baseline'; agent = 'running' }
    # Not asked again, even with the redistributable's registration gone:
    # nothing about the runtime changes on a repair, and `msiexec /f` could not
    # pass the override.
    @{ unregister = $true }
    @{ repair = 'new.msi'; runtime = 'baseline'; agent = 'running' }
  )
  'upgrade, default' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; runtime = 'present'; agent = 'running'; notVersion = $PreviousVersion }
  )
  'upgrade, runtime deselected, no redistributable: refused' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
  )
  # The earlier NSClient++ raised the shared runtime to its own version. A
  # redistributable older than that only keeps the files it shipped: with the
  # runtime deselected, the old product's removal would leave the newer
  # msvcp140.dll without the vcruntime140_1.dll it imports. Refused, with either
  # of the two older redistributables.
  'upgrade, runtime deselected, redistributable older than the runtime on disk: refused' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; runtime = 'baseline'; agent = 'running'; version = $PreviousVersion }
  )
  'upgrade, runtime deselected, oldest supported redistributable: refused' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ redist = 'redist-min.exe' }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; runtime = 'baseline'; agent = 'running'; version = $PreviousVersion }
  )
  # What the operator does instead: bring the redistributable up to date
  # first. It then owns every file of the runtime on disk.
  'upgrade, runtime deselected, current redistributable installed first' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ redist = 'redist-current.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'baseline'; agent = 'running'; notVersion = $PreviousVersion }
    @{ remove = 'new.msi'; runtime = 'baseline'; agent = 'absent' }
  )

  # What an upgrade keeps. Every one of these starts from a real install of a
  # published release and upgrades it the way an unattended update does: the
  # package and nothing else on the command line.
  'upgrade keeps: a default install stays complete, automatic and running' = @(
    @{ install = 'from.msi'; agent = 'running'; version = $UpgradeFromVersion; startup = 'Automatic'; present = $python }
    @{ install = 'new.msi'; agent = 'running'; notVersion = $UpgradeFromVersion; startup = 'Automatic'; status = 'Running'; present = ($python + $checks) }
  )
  'upgrade keeps: a deselected feature stays out' = @(
    @{ install = 'from.msi'; args = $withoutPython; agent = 'running'; version = $UpgradeFromVersion; missing = $python; present = $checks }
    @{ install = 'new.msi'; agent = 'running'; notVersion = $UpgradeFromVersion; missing = $python; present = $checks }
  )
  # ADDLOCAL on the command line is the operator deciding again.
  'upgrade keeps: features named on the command line still win' = @(
    @{ install = 'from.msi'; args = $withoutPython; agent = 'running'; version = $UpgradeFromVersion; missing = $python }
    @{ install = 'new.msi'; args = @('ADDLOCAL=ALL'); agent = 'running'; notVersion = $UpgradeFromVersion; present = ($python + $checks) }
  )
  'upgrade keeps: a stopped service on manual start' = @(
    @{ install = 'from.msi'; agent = 'running'; version = $UpgradeFromVersion }
    @{ service = @{ startup = 'Manual'; status = 'Stopped' } }
    @{ install = 'new.msi'; agent = 'installed'; notVersion = $UpgradeFromVersion; startup = 'Manual'; status = 'Stopped' }
  )
  # The two are kept separately: a manual service that was running is started
  # again, still manual.
  'upgrade keeps: a running service on manual start' = @(
    @{ install = 'from.msi'; agent = 'running'; version = $UpgradeFromVersion }
    @{ service = @{ startup = 'Manual' } }
    @{ install = 'new.msi'; agent = 'running'; notVersion = $UpgradeFromVersion; startup = 'Manual'; status = 'Running' }
  )
  'upgrade keeps: a disabled service' = @(
    @{ install = 'from.msi'; agent = 'running'; version = $UpgradeFromVersion }
    @{ service = @{ startup = 'Disabled'; status = 'Stopped' } }
    @{ install = 'new.msi'; agent = 'installed'; notVersion = $UpgradeFromVersion; startup = 'Disabled'; status = 'Stopped' }
  )
  # A stopped service on automatic start is not started either; its start type
  # is what the package writes anyway.
  'upgrade keeps: a stopped service on automatic start' = @(
    @{ install = 'from.msi'; agent = 'running'; version = $UpgradeFromVersion }
    @{ service = @{ status = 'Stopped' } }
    @{ install = 'new.msi'; agent = 'installed'; notVersion = $UpgradeFromVersion; startup = 'Automatic'; status = 'Stopped' }
  )
  # The way back to what an upgrade used to do.
  'upgrade keeps: KEEP_SERVICE_STATE=0 resets the service' = @(
    @{ install = 'from.msi'; agent = 'running'; version = $UpgradeFromVersion }
    @{ service = @{ startup = 'Manual'; status = 'Stopped' } }
    @{ install = 'new.msi'; args = @('KEEP_SERVICE_STATE=0'); agent = 'running'; notVersion = $UpgradeFromVersion; startup = 'Automatic'; status = 'Running' }
  )
  # The runtime is a feature like any other, so leaving it out is remembered
  # too - and the upgrade must then leave the shared runtime alone.
  'upgrade keeps: the runtime stays deselected' = @(
    @{ redist = 'redist-current.exe' }
    @{ install = 'from.msi'; args = $deselect; runtime = 'baseline'; agent = 'running'; version = $UpgradeFromVersion }
    @{ install = 'new.msi'; runtime = 'baseline'; agent = 'running'; notVersion = $UpgradeFromVersion }
    @{ remove = 'new.msi'; runtime = 'baseline'; agent = 'absent' }
  )
  # A remembered choice is checked like a typed one: with the redistributable
  # gone, an upgrade that would leave the product without a runtime is refused
  # rather than allowed to take the agent's runtime away.
  'upgrade keeps: the runtime stays deselected, redistributable gone: refused' = @(
    @{ redist = 'redist-current.exe' }
    @{ install = 'from.msi'; args = $deselect; runtime = 'baseline'; agent = 'running'; version = $UpgradeFromVersion }
    @{ unregister = $true }
    @{ install = 'new.msi'; exit = 1603; runtime = 'baseline'; agent = 'running'; version = $UpgradeFromVersion }
  )
}

$failed = @()
foreach ($name in $scenarios.Keys) {
  if ($Matches -and $name -notmatch $Matches) { continue }
  Write-Host ""
  Write-Host "Testing: $name"
  @{ bundled = $bundled; system = $systemFolder; agent = $agent; redistArch = $redistArch; steps = $scenarios[$name] } | ConvertTo-Json -Depth 6 | Set-Content (Join-Path $work 'scenario.json')
  docker run --rm -v "${work}:C:\work" $Image powershell -NoProfile -ExecutionPolicy Bypass -File C:\work\in-container.ps1
  if ($LASTEXITCODE -ne 0) {
    Write-Host "! Test failed."
    $failed += $name
  } else {
    Write-Host "- Test passed."
  }
}

Write-Host ""
if ($failed.Count -gt 0) {
  Write-Host "! $($failed.Count) of the runtime scenarios failed:"
  $failed | ForEach-Object { Write-Host "   $_" }
  exit 1
}
Write-Host "* All runtime scenarios passed."
