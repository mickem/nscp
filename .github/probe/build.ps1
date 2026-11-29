# Temporary diagnostic for #1776: build the stand-in MSIs.
$ErrorActionPreference = 'Stop'
$redist = 'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Redist\MSVC'
$default = Join-Path $redist 'v143\MergeModules\Microsoft_VC143_CRT_x64.msm'
$agentOnly = (Get-ChildItem $redist -Recurse -Filter 'Microsoft_VC141_CRT_x64.msm' | Select-Object -First 1).FullName
Write-Host "default:    $default"
Write-Host "agent-only: $agentOnly"
$wix = Join-Path $env:WIX 'bin'
$nscp = '0B36E3B7-0042-452d-B376-57E0C07ADDBB'
$other = '7D3C2A51-6E0B-4B0E-9B55-0C2F4E1D8A11'
New-Item -ItemType Directory -Force work | Out-Null
Push-Location .github\probe
function Build($file, $name, $version, $upgradeCode, [string[]]$sice) {
  Write-Host "== building $file ($name $version) suppressing: $($sice -join ' ')"
  & "$wix\candle.exe" -nologo -arch x64 "-dName=$name" "-dVersion=$version" "-dUpgradeCode=$upgradeCode" "-dCrtDefault=$default" "-dCrtAgentOnly=$agentOnly" -out "$file.wixobj" stub.wxs | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "candle failed" }
  $sflags = $sice | ForEach-Object { "-sice:$_" }
  & "$wix\light.exe" -nologo @sflags -out "..\..\work\$file.msi" "$file.wixobj" | Out-Host
  return $LASTEXITCODE
}
# First with nothing suppressed, to see every validation complaint.
$code = Build 'unsuppressed' 'NSCP stub' '0.90.0.0' $nscp @()
Write-Host "   light exit code with no suppression: $code"
$sice = @('ICE03', 'ICE08', 'ICE30', 'ICE61', 'ICE82', 'ICE25')
foreach ($b in @(
    @('stub-v1', 'NSCP stub', '0.90.0.0', $nscp),
    @('stub-v2', 'NSCP stub', '0.99.0.0', $nscp),
    @('other', 'Other product', '1.0.0.0', $other))) {
  $code = Build $b[0] $b[1] $b[2] $b[3] $sice
  if ($code -ne 0) { throw "light failed for $($b[0])" }
}
Pop-Location
Get-ChildItem work
