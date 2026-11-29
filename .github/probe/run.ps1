# Temporary diagnostic for #1776: run every scenario in its own clean container.
$scenarios = [ordered]@{
  'clean, default'                                  = 'stub-v2'
  'clean, agent-only'                               = 'stub-v2 VCRUNTIME=agent-only'
  'clean, agent-only spelled in capitals'           = 'stub-v2 VCRUNTIME=AGENT-ONLY'
  'clean, invalid value'                            = 'stub-v2 VCRUNTIME=bogus'
  'agent-only, then uninstall'                      = 'stub-v2 VCRUNTIME=agent-only; remove stub-v2'
  'agent-only, upgrade with no property'            = 'stub-v1 VCRUNTIME=agent-only; stub-v2'
  'agent-only, upgrade back to default'             = 'stub-v1 VCRUNTIME=agent-only; stub-v2 VCRUNTIME=default'
  'default, upgrade to agent-only'                  = 'stub-v1; stub-v2 VCRUNTIME=agent-only'
  'default, upgrade with no property'               = 'stub-v1; stub-v2'
  'real 0.27.0, upgrade to agent-only'              = 'NSCP; stub-v2 VCRUNTIME=agent-only'
  'real 0.27.0, upgrade to default'                 = 'NSCP; stub-v2'
  'other software has 14.44, ours agent-only, then ours removed' = 'other; stub-v2 VCRUNTIME=agent-only; remove stub-v2'
  'other software has 14.16, ours default, then ours removed'    = 'other VCRUNTIME=agent-only; stub-v2; remove stub-v2'
  'other software has 14.16, ours agent-only, other removed'     = 'other VCRUNTIME=agent-only; stub-v2 VCRUNTIME=agent-only; remove other'
}
Copy-Item .github\probe\scenario.ps1 work\
foreach ($name in $scenarios.Keys) {
  Write-Host "== $name"
  docker run --rm -v "${PWD}\work:C:\work" mcr.microsoft.com/windows/servercore:ltsc2022 powershell -NoProfile -ExecutionPolicy Bypass -File C:\work\scenario.ps1 -Steps $scenarios[$name]
}
