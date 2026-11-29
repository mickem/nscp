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
  # The release an upgrade is tested from: the last one whose MSI always
  # installed the runtime.
  [string]$PreviousVersion = '0.27.0',
  [string]$Image = 'mcr.microsoft.com/windows/servercore:ltsc2022',
  [string]$Matches = ''
)
$ErrorActionPreference = 'Stop'

$msi = Get-ChildItem $Path -Filter '*-x64.msi' | Select-Object -First 1
if (-not $msi) { throw "No x64 MSI found in $Path" }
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
Get-File "https://github.com/mickem/nscp/releases/download/$PreviousVersion/NSCP-$PreviousVersion-x64.msi" (Join-Path $work 'previous.msi')
# The Visual Studio 2019 redistributable: a runtime that is sufficient for the
# agent and older than the one the MSI bundles, standing in for the runtime
# some other software on the host depends on.
Write-Host "* Downloading an older Microsoft Visual C++ Redistributable"
Get-File 'https://aka.ms/vs/16/release/vc_redist.x64.exe' (Join-Path $work 'redist.exe')

# The version of the runtime inside an MSI, read from its File table.
function Get-BundledRuntime($file) {
  $installer = New-Object -ComObject WindowsInstaller.Installer
  $invoke = { param($o, $name, $kind, $callArgs) $o.GetType().InvokeMember($name, $kind, $null, $o, $callArgs) }
  $db = & $invoke $installer 'OpenDatabase' 'InvokeMethod' @($file, 0)
  $view = & $invoke $db 'OpenView' 'InvokeMethod' @('SELECT `FileName`, `Version` FROM `File`')
  $null = & $invoke $view 'Execute' 'InvokeMethod' $null
  while ($true) {
    $record = & $invoke $view 'Fetch' 'InvokeMethod' $null
    if (-not $record) { return $null }
    $name = & $invoke $record 'StringData' 'GetProperty' @(1)
    if ($name -match '(^|\|)vcruntime140\.dll$') {
      return (& $invoke $record 'StringData' 'GetProperty' @(2))
    }
  }
}
$bundled = Get-BundledRuntime (Join-Path $work 'new.msi')
if (-not $bundled) { throw "The MSI carries no vcruntime140.dll" }
$redist = ((Get-Item (Join-Path $work 'redist.exe')).VersionInfo.FileVersion -split ' ')[0]
Write-Host "* The MSI bundles Visual C++ runtime $bundled; the older redistributable is $redist"
if ([version]$redist -ge [version]$bundled) {
  throw "The stand-in redistributable ($redist) is not older than the bundled runtime ($bundled), so the scenarios would prove nothing"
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
  'upgrade, default' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; runtime = 'present'; agent = 'running' }
  )
  'upgrade, runtime deselected, no redistributable: refused' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ install = 'new.msi'; args = $deselect; exit = 1603; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
  )
  'upgrade, runtime deselected, redistributable installed first' = @(
    @{ install = 'previous.msi'; runtime = 'present'; agent = 'running'; version = $PreviousVersion }
    @{ redist = 'redist.exe' }
    @{ install = 'new.msi'; args = $deselect; runtime = 'present'; agent = 'running' }
  )
}

$failed = @()
foreach ($name in $scenarios.Keys) {
  if ($Matches -and $name -notmatch $Matches) { continue }
  Write-Host ""
  Write-Host "Testing: $name"
  @{ bundled = $bundled; steps = $scenarios[$name] } | ConvertTo-Json -Depth 6 | Set-Content (Join-Path $work 'scenario.json')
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
