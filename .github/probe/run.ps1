# Temporary diagnostic for #1776: run every scenario in its own clean container.
$scenarios = [ordered]@{
  'clean, default'                                              = 'single-v2'
  'clean, default, repair, uninstall'                           = 'single-v2; repair single-v2; remove single-v2'
  'clean, agent-only, repair, uninstall'                        = 'single-v2 VCRUNTIME=agent-only; repair single-v2; remove single-v2'
  'clean, agent-only in capitals'                               = 'single-v2 VCRUNTIME=AGENT-ONLY'
  'clean, invalid value'                                        = 'single-v2 VCRUNTIME=bogus'
  'agent-only, upgrade with no property (remembered)'           = 'single-v1 VCRUNTIME=agent-only; single-v2'
  'agent-only, upgrade back to default'                         = 'single-v1 VCRUNTIME=agent-only; single-v2 VCRUNTIME=default'
  'default, upgrade to agent-only, then uninstall'              = 'single-v1; single-v2 VCRUNTIME=agent-only; remove single-v2'
  'default, upgrade with no property'                           = 'single-v1; single-v2'
  'real 0.27.0, upgrade to agent-only, then uninstall'          = 'NSCP; single-v2 VCRUNTIME=agent-only; remove single-v2'
  'real 0.27.0, upgrade to default'                             = 'NSCP; single-v2'
  'redistributable 14.29, agent-only, repair, uninstall'        = 'REDIST; single-v2 VCRUNTIME=agent-only; repair single-v2; remove single-v2'
  'redistributable 14.29, default, uninstall'                   = 'REDIST; single-v2; remove single-v2'
  'redistributable 14.29, agent-only, upgrade to default'       = 'REDIST; single-v1 VCRUNTIME=agent-only; single-v2 VCRUNTIME=default'
  'other product 14.44, agent-only, ours removed'               = 'other-default; single-v2 VCRUNTIME=agent-only; remove single-v2'
  'other product 14.16, agent-only, other removed'              = 'other-agent; single-v2 VCRUNTIME=agent-only; remove other-agent'
  'agent-only, then redistributable 14.29, then uninstall ours' = 'single-v2 VCRUNTIME=agent-only; REDIST; remove single-v2'
}
foreach ($k in @($scenarios.Keys)) { $scenarios[$k] = $scenarios[$k] -replace 'REDIST', 'exe redist-1429 /install /quiet /norestart' }
Copy-Item .github\probe\scenario.ps1 work\
foreach ($name in $scenarios.Keys) {
  Write-Host "== $name"
  docker run --rm -v "${PWD}\work:C:\work" mcr.microsoft.com/windows/servercore:ltsc2022 powershell -NoProfile -ExecutionPolicy Bypass -File C:\work\scenario.ps1 -Steps $scenarios[$name]
}
