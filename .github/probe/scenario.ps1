# Temporary diagnostic for #1776, runs INSIDE a clean servercore container.
# -Steps is a ';' separated list; each step is "<msi-name> [msiexec args]" to
# install, or "remove <msi-name>" to uninstall.
param([string]$Steps)
$ErrorActionPreference = 'Continue'
function Show-State($label) {
  Write-Host "   -- $label"
  $found = $false
  foreach ($pattern in 'vcruntime140*.dll', 'msvcp140*.dll') {
    Get-ChildItem 'C:\Windows\System32' -Filter $pattern -ErrorAction SilentlyContinue | Where-Object { $_.Name -notmatch 'clr0400' } | ForEach-Object {
      $found = $true
      "      {0,-16} {1}" -f ($_.VersionInfo.FileVersion -split ' ')[0], $_.Name
    }
  }
  if (-not $found) { Write-Host "      (no runtime)" }
  $shared = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\SharedDLLs' -ErrorAction SilentlyContinue
  if ($shared) {
    $shared.PSObject.Properties | Where-Object { $_.Name -match '\\vcruntime140(_1)?\.dll$' } | ForEach-Object { "      SharedDLLs count {0} for {1}" -f $_.Value, (Split-Path $_.Name -Leaf) }
  }
  $v = (Get-ItemProperty 'HKLM:\Software\NSCP stub\Installer' -ErrorAction SilentlyContinue).vcruntime
  if ($v) { Write-Host "      remembered choice: $v" }
  foreach ($key in 'HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\VisualStudio\14.0\VC\Runtimes\x64') {
    $r = Get-ItemProperty $key -ErrorAction SilentlyContinue
    if ($r) { Write-Host ("      redist key {0}: Installed={1} Version={2}" -f ($key -replace '^.*SOFTWARE\\', ''), $r.Installed, $r.Version) }
  }
  if (Test-Path 'C:\Program Files\NSCP stub') { Write-Host "      stub installed: $((Get-ChildItem 'C:\Program Files\NSCP stub').Name -join ', ')" }
  $nscp = 'C:\Program Files\NSClient++\nscp.exe'
  if (Test-Path $nscp) { & $nscp --version; Write-Host "      nscp --version exit code: $LASTEXITCODE" }
}
$n = 0
foreach ($step in ($Steps -split ';')) {
  $n++
  $parts = $step.Trim() -split '\s+'
  if ($parts[0] -eq 'exe') {
    $exeArgs = @($parts | Select-Object -Skip 2)
    $p = Start-Process "C:\work\$($parts[1]).exe" -ArgumentList $exeArgs -Wait -PassThru
    Write-Host "   step ${n}: $($parts[1]).exe $($exeArgs -join ' ') -> exit $($p.ExitCode)"
    Show-State "after step $n"
    continue
  }
  if ($parts[0] -eq 'repair') {
    $msiArgs = @('/fomus', "C:\work\$($parts[1]).msi")
  } elseif ($parts[0] -eq 'remove') {
    $msiArgs = @('/x', "C:\work\$($parts[1]).msi")
  } else {
    $msiArgs = @('/i', "C:\work\$($parts[0]).msi") + @($parts | Select-Object -Skip 1)
  }
  $log = "C:\work\log-$n.txt"
  $p = Start-Process msiexec.exe -ArgumentList ($msiArgs + @('/qn', '/l*v', $log)) -Wait -PassThru
  Write-Host "   step ${n}: msiexec $($msiArgs -join ' ') -> exit $($p.ExitCode)"
  if ($p.ExitCode -ne 0 -and (Test-Path $log)) {
    Get-Content $log | Select-String -Pattern 'Return value 3|Error \d{4}|Visual C\+\+ runtime feature' | Select-Object -First 12 | ForEach-Object { "      " + $_.Line }
  }
  Show-State "after step $n"
}
exit 0
