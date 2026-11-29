# Temporary diagnostic for #1776: run every scenario in its own clean container.
$scenarios = [ordered]@{
  'clean, default flavour'                                    = 'default-v2'
  'clean, agent-only flavour, then uninstall'                 = 'agent-v2; remove agent-v2'
  'default flavour, upgrade to agent-only flavour'            = 'default-v1; agent-v2'
  'agent-only flavour, upgrade to default flavour'            = 'agent-v1; default-v2'
  'agent-only flavour, upgrade to agent-only flavour'         = 'agent-v1; agent-v2'
  'real 0.27.0, upgrade to agent-only flavour'                = 'NSCP; agent-v2'
  'other product has 14.44, ours agent-only, ours removed'    = 'other-default; agent-v2; remove agent-v2'
  'other product has 14.16, ours default, ours removed'       = 'other-agent; default-v2; remove default-v2'
  'other product has 14.16, ours agent-only, other removed'   = 'other-agent; agent-v2; remove other-agent'
  'redistributable 14.29, ours agent-only, ours removed'      = 'exe redist-1429 /install /quiet /norestart; agent-v2; remove agent-v2'
  'redistributable 14.29, ours default, ours removed'         = 'exe redist-1429 /install /quiet /norestart; default-v2; remove default-v2'
  'redistributable 14.44, real 0.27.0, 0.27.0 removed'        = 'exe redist-1444 /install /quiet /norestart; NSCP; remove NSCP'
  'real 0.27.0, then redistributable 14.29'                   = 'NSCP; exe redist-1429 /install /quiet /norestart'
}
Copy-Item .github\probe\scenario.ps1 work\
foreach ($name in $scenarios.Keys) {
  Write-Host "== $name"
  docker run --rm -v "${PWD}\work:C:\work" mcr.microsoft.com/windows/servercore:ltsc2022 powershell -NoProfile -ExecutionPolicy Bypass -File C:\work\scenario.ps1 -Steps $scenarios[$name]
}
