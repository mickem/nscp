# Temporary diagnostic for #1776: print the runtime version inside each CRT
# merge module Visual Studio has on this machine.
$root = 'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Redist\MSVC'
$installer = New-Object -ComObject WindowsInstaller.Installer
function Invoke-Com($obj, $name, $kind, $callArgs) {
  return $obj.GetType().InvokeMember($name, $kind, $null, $obj, $callArgs)
}
Get-ChildItem $root -Recurse -Filter 'Microsoft_VC*_CRT_x*.msm' | Where-Object { $_.Name -notmatch 'Debug' -and $_.FullName -notmatch 'v143' } | ForEach-Object {
  Write-Host "== $($_.FullName.Substring($root.Length))"
  try {
    $db = Invoke-Com $installer 'OpenDatabase' 'InvokeMethod' @($_.FullName, 0)
    $view = Invoke-Com $db 'OpenView' 'InvokeMethod' @('SELECT `Component`, `ComponentId`, `Directory_`, `Attributes`, `Condition`, `KeyPath` FROM `Component`')
    $null = Invoke-Com $view 'Execute' 'InvokeMethod' $null
    while ($true) {
      $rec = Invoke-Com $view 'Fetch' 'InvokeMethod' $null
      if (-not $rec) { break }
      $f = @(); for ($i = 1; $i -le 6; $i++) { $f += [string](Invoke-Com $rec 'StringData' 'GetProperty' @($i)) }
      "   {0} attr={1} dir={2} key={3} cond=[{4}] id={5}" -f $f[1], $f[3], ($f[2] -replace '\..*',''), ($f[5] -replace '\..*',''), $f[4], ($f[0] -replace '\..*','')
    }
  } catch {
    Write-Host "   ! $($_.Exception.Message)"
  }
}
exit 0
