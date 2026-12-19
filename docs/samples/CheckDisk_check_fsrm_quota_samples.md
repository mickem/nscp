The output below is illustrative: it was rendered by the check from synthetic
quota rows, not captured from a live file server.

**Default check:**

One department share is over 85% of its quota; the volume it lives on has
plenty of free space, so `check_drivesize` stays OK. Only the quotas with a
problem are listed. Disabled quotas are left out by the default filter.

```
check_fsrm_quota
WARNING: D:\Shares\Finance: 8.8GB/10GB used (88%)|'D:\Shares\Finance_used_pct'=88%;85;95 'D:\Shares\HR_used_pct'=41%;85;95
```

When every quota is below the thresholds:

```
check_fsrm_quota
OK: All 2 quota(s) are ok.|'D:\Shares\Finance_used_pct'=62%;85;95 'D:\Shares\HR_used_pct'=41%;85;95
```

**Short thresholds:**

`-w` and `-c` bound `used_pct`.

```
check_fsrm_quota -w 90 -c 98
OK: All 2 quota(s) are ok.|'D:\Shares\Finance_used_pct'=88%;90;98 'D:\Shares\HR_used_pct'=41%;90;98
```

**Alert on the thresholds configured in FSRM rather than one percentage:**

Each FSRM quota carries its own notification thresholds (85%, 95%, ...).
`quota_state` is `threshold` once usage reaches any of them and `exceeded`
once usage has reached the limit, so the quota administrator's settings drive
the alert.

```
check_fsrm_quota "warning=quota_state = 'threshold'" "critical=quota_state = 'exceeded'" "detail-syntax=${path}: ${used_pct}% (threshold ${threshold_reached}% of ${thresholds})"
CRITICAL: D:\Shares\Finance: 88% (threshold 85% of 85, 95), D:\Users\jdoe: 100% (threshold 95% of 85, 95)
```

**Only the hard quotas under one folder, with free space in GB:**

```
check_fsrm_quota "filter=disabled = 0 and soft_limit = 0 and path like 'D:\Users\'" "warning=free < 1G" "critical=free < 200M" "detail-syntax=${path}: %(format_bytes(free, 'GB', 1)) GB free"
WARNING: D:\Users\jdoe: 0.6 GB free|'D:\Users\jdoe_free'=644245094B;1073741824;209715200
```

**A file server that must enforce quotas:**

A server without the FSRM role, or without any quota, is OK by default. Turn
that into an alert where quotas are expected:

```
check_fsrm_quota empty-state=critical
CRITICAL: No FSRM quotas found
```
