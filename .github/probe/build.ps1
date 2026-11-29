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
function Build($file, $name, $version, $upgradeCode, $crt) {
  Write-Host "== building $file ($name $version) with $(Split-Path $crt -Leaf)"
  & "$wix\candle.exe" -nologo -arch x64 "-dName=$name" "-dVersion=$version" "-dUpgradeCode=$upgradeCode" "-dCrt=$crt" -out "$file.wixobj" stub.wxs | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "candle failed" }
  & "$wix\light.exe" -nologo -sice:ICE03 -out "..\..\work\$file.msi" "$file.wixobj" | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "light failed for $file" }
}
Build 'other-default' 'Other product' '1.0.0.0' $other $default
Build 'other-agent' 'Other product' '1.0.0.0' $other $agentOnly

function BuildFeature($file, $version) {
  Write-Host "== building $file ($version)"
  & "$wix\candle.exe" -nologo -arch x64 "-dVersion=$version" "-dCrt=$default" -out "$file.wixobj" feature.wxs | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "candle failed" }
  & "$wix\light.exe" -nologo -sice:ICE03 -out "..\..\work\$file.msi" "$file.wixobj" | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "light failed for $file" }
}
BuildFeature 'feature-v1' '0.90.0.0'
BuildFeature 'feature-v2' '0.99.0.0'
Pop-Location
Copy-Item (Join-Path $redist 'v143\vc_redist.x64.exe') work\redist-1444.exe
curl.exe -sSL --fail -o work\redist-1429.exe https://aka.ms/vs/16/release/vc_redist.x64.exe
Get-ChildItem work | ForEach-Object { "{0,10} {1} {2}" -f $_.Length, $_.Name, $_.VersionInfo.FileVersion }
