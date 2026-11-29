# Installer tests for the Visual C++ runtime (GitHub #1776).
#
# The ordinary installer tests run on the build runner, which already has a
# newer Visual C++ runtime than any MSI carries - there, the installer never
# installs or replaces one, so nothing about the runtime can be observed. These
# run each scenario in a fresh Windows Server Core container instead: a machine
# with no Visual C++ runtime at all, which is what a real upgrade from a
# previous release needs too.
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
  [string]$Image = 'mcr.microsoft.com/windows/servercore:ltsc2022',
  [string]$Matches = ''
)
$ErrorActionPreference = 'Stop'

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
# The Visual Studio 2019 redistributable: a runtime that is sufficient for the
# agent and older than the one the MSI bundles, standing in for the runtime
# some other software on the host depends on.
Write-Host "* Downloading an older Microsoft Visual C++ Redistributable"
Get-File "https://aka.ms/vs/16/release/vc_redist.$redistArch.exe" (Join-Path $work 'redist.exe')
# And the Visual Studio 2017 one: 14.16, the oldest runtime the agent runs on
# and so the oldest the installer accepts in place of its own.
Write-Host "* Downloading the oldest supported Microsoft Visual C++ Redistributable"
Get-File "https://aka.ms/vs/15/release/vc_redist.$redistArch.exe" (Join-Path $work 'redist-min.exe')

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

$deselect = @('ADDLOCAL=ALL', 'REMOVE=VCRuntime')
$scenarios = [ordered]@{
  'clean machine, default install' = @(
    @{ install = 'new.msi'; runtime = 'bundled'; agent = 'running' }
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
    @{ register = @{ installed = 1; major = 14; minor = 0 } }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; agent = 'absent' }
  )
  # The key outlives an uninstall of the redistributable, with Installed = 0.
  'an uninstalled redistributable still registered, runtime deselected: refused' = @(
    @{ register = @{ installed = 0; major = 14; minor = 29 } }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; agent = 'absent' }
  )
  'oldest supported redistributable present, runtime deselected: left alone' = @(
    @{ redist = 'redist-min.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'baseline'; agent = 'running' }
    @{ remove = 'new.msi'; runtime = 'baseline'; agent = 'absent' }
  )
  # A product installed without the runtime is asked again on every later
  # repair or change. The registration is removed by hand to stand in for a
  # redistributable that has since gone; the runtime files stay, so the agent
  # keeps running and only the installer's answer is under test.
  'runtime deselected, redistributable later gone: repair refused until overridden' = @(
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'baseline'; agent = 'running' }
    @{ repair = 'new.msi'; runtime = 'baseline'; agent = 'running' }
    @{ unregister = $true }
    @{ repair = 'new.msi'; exit = 1603; runtime = 'baseline'; agent = 'running' }
    @{ repair = 'new.msi'; args = @('SKIP_VCRUNTIME_CHECK=1'); runtime = 'baseline'; agent = 'running' }
  )
  'upgrade, default' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; runtime = 'present'; agent = 'running'; notVersion = $PreviousVersion }
  )
  'upgrade, runtime deselected, no redistributable: refused' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
  )
  'upgrade, runtime deselected, redistributable installed first' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'present'; agent = 'running'; notVersion = $PreviousVersion }
  )
  # The same at the minimum the installer accepts: the old product's removal
  # must leave the runtime in place with only a 14.16 redistributable to keep it.
  'upgrade, runtime deselected, oldest supported redistributable installed first' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ redist = 'redist-min.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'present'; agent = 'running'; notVersion = $PreviousVersion }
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
