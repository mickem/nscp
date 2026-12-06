---
icon: "🔧 🔒"
modules: [core, CheckProxmox, CheckKubernetes]
action: none
---
**`token id` and `token file` are no longer shown as `***`.** Nothing to do.
Settings whose name contains `token` are redacted by name, which also hid
two keys that hold no credential: `token id`, the public name of an API
token (`user@realm!name` for `CheckProxmox`), and `token file`, the path of
the file a secret is read from (`CheckProxmox`, `CheckKubernetes`). `nscp
settings --show` / `--list` and `GET /api/v2/settings` now print their
values, so a host can be asked which token it is configured for. `token
secret`, a bare `token` and every other name that reads as a credential are
redacted as before. See the
[security notice](../security/notices.md#token-id-and-token-file-settings-are-no-longer-redacted).
