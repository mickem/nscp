#### About `check_fsrm_quota`

`check_fsrm_quota` reports the quotas of **File Server Resource Manager**
(FSRM), one row per quota, read from `MSFT_FSRMQuota` in the
`root\Microsoft\Windows\FSRM` WMI namespace. On a quota-managed file server
the volume can be 60% free while a user's or a department's quota on it is
full - writes fail for that user, and no volume-level check
(`check_drivesize`, `check_uncpath`) notices.

`size` is the quota limit, `used` what is charged to it, and `used_pct` the
share of the limit in use. A **soft** quota (`soft_limit = 1`) only monitors
and does not block writes, so its `used` can pass the limit: `used_pct` then
goes above 100 and `free` stays at 0.

`thresholds` lists the notification thresholds configured on the quota, and
`threshold_reached` is the highest of them the usage has reached (compared
exactly, not through the rounded `used_pct`). `quota_state` sums this up:
`exceeded` when usage has reached the limit, `threshold` when a configured
threshold is reached, otherwise `ok`. Thresholding on `quota_state` lets the
per-quota settings in FSRM decide when to alert instead of one percentage for
every quota.

Defaults: **WARNING** when `used_pct > 85`, **CRITICAL** when `used_pct > 95`,
and the filter `disabled = 0` leaves out disabled quotas. The empty state is
**OK**: a server without the FSRM role service, or without quotas, is not a
problem in itself - pass `empty-state=critical` where quotas are expected.
Any other WMI failure (access denied, the FSRM service not answering) is
reported as UNKNOWN rather than as "no quotas".

Only quotas are covered: file screens and storage reports are not.
