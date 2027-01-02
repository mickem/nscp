---
icon: "🩺 🔒"
modules: [core, WEBServer, Scheduler]
action: conditional
---
**System health: the agent knows whether anything on the host is failing (experimental).** Nothing to do on a default install; a custom web role needs a new grant to see it.

- **What it is:** the agent keeps the current state of every check that passes through it - asked for over NRPE or REST, scheduled, or submitted by a real-time filter or a script - and the worst of them is the status of the system. A failing check is listed until it passes again. The web UI shows it as the **System health** card on the dashboard and [`GET /api/v2/health`](../api/rest/health.md) serves it.
- **Events:** `health:degraded` is sent when the overall status leaves OK or changes, `health:restored` when it is OK again. A script or module that subscribes to `*` receives them too.
- **The grant is `health.get`**, held by the built-in `full` role only. Add it to a custom role that should see the card. It shows the output of checks other callers ran, see the [security notice](../security/notices.md#system-health-exposes-the-current-check-output-to-healthget).
- **`remove after`** under `[/settings/core/health]` (default `60m`) is how long a check may be silent before it is taken to be removed. **If a check runs less often than once an hour**, raise it above that interval, or the check drops off the list between two runs even while it is failing. `enabled = false` turns system health off.
