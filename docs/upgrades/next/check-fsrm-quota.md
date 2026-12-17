---
icon: "📊"
modules: [CheckDisk]
action: none
---
**CheckDisk: a new `check_fsrm_quota` check for File Server Resource Manager quotas.** Nothing to do: it is a new, experimental command and changes no existing check. On a quota-managed Windows file server a volume can have plenty of free space while a user's or a department's quota on it is full, which `check_drivesize` does not see. `check_fsrm_quota` reads every FSRM quota (`MSFT_FSRMQuota`) and reports its limit, usage and the share of the limit in use, whether it is a soft quota, and the notification thresholds configured on it, so a check can alert on one percentage for every quota (`used_pct`, WARNING above 85% and CRITICAL above 95% by default) or on the thresholds each quota already has (`quota_state`). Disabled quotas are left out by default, and a server without the FSRM role reports OK with "No FSRM quotas found". See [check_fsrm_quota](../reference/check/CheckDisk.md#check_fsrm_quota).
