# Temporary diagnostic for #1776: run every scenario in its own clean container.
$scenarios = [ordered]@{
  'clean, default'                                         = 'feature-v2'
  'clean, feature deselected'                              = 'feature-v2 REMOVE=VCRuntime'
  'clean, ADDLOCAL=ALL and feature deselected'             = 'feature-v2 ADDLOCAL=ALL REMOVE=VCRuntime'
  'clean, ADDLOCAL without the feature'                    = 'feature-v2 ADDLOCAL=Main,Extra'
  'clean, feature deselected, check overridden'            = 'feature-v2 REMOVE=VCRuntime SKIP_VCRUNTIME_CHECK=1'
  'clean, another feature deselected'                      = 'feature-v2 REMOVE=Extra'
  'redistributable 14.29, feature deselected, uninstall'   = 'REDIST29; feature-v2 REMOVE=VCRuntime; remove feature-v2'
  'redistributable 14.29, ADDLOCAL=ALL deselected'         = 'REDIST29; feature-v2 ADDLOCAL=ALL REMOVE=VCRuntime'
  'redistributable 14.29, default, uninstall'              = 'REDIST29; feature-v2; remove feature-v2'
  'redistributable 14.29, deselected, repair, upgrade deselected' = 'REDIST29; feature-v1 REMOVE=VCRuntime; repair feature-v1; feature-v2 REMOVE=VCRuntime'
  'redistributable 14.29, deselected, upgrade with default' = 'REDIST29; feature-v1 REMOVE=VCRuntime; feature-v2'
  'sole owner, upgrade deselected'                         = 'feature-v1; feature-v2 REMOVE=VCRuntime'
  'sole owner, upgrade deselected, check overridden'       = 'feature-v1; feature-v2 REMOVE=VCRuntime SKIP_VCRUNTIME_CHECK=1'
  'real 0.27.0, upgrade deselected'                        = 'NSCP; feature-v2 REMOVE=VCRuntime'
  'real 0.27.0, redistributable 14.44, upgrade deselected' = 'NSCP; REDIST44; feature-v2 REMOVE=VCRuntime'
  'real 0.27.0, redistributable 14.29, upgrade deselected' = 'NSCP; REDIST29; feature-v2 REMOVE=VCRuntime'
  'other product 14.44, feature deselected'                = 'other-default; feature-v2 REMOVE=VCRuntime'
  'default, then remove just the feature later'            = 'feature-v2; feature-v2 REMOVE=VCRuntime'
}
foreach ($k in @($scenarios.Keys)) { $scenarios[$k] = $scenarios[$k] -replace 'REDIST29', 'exe redist-1429 /install /quiet /norestart' -replace 'REDIST44', 'exe redist-1444 /install /quiet /norestart' }
Copy-Item .github\probe\scenario.ps1 work\
foreach ($name in $scenarios.Keys) {
  Write-Host "== $name"
  docker run --rm -v "${PWD}\work:C:\work" mcr.microsoft.com/windows/servercore:ltsc2022 powershell -NoProfile -ExecutionPolicy Bypass -File C:\work\scenario.ps1 -Steps $scenarios[$name]
}
