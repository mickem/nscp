---
title: "token id and token file settings are no longer redacted"
fixed_in: 0.29.0
severity: "Informational"
modules: [core, CheckProxmox, CheckKubernetes]
action: none
---
A setting whose name reads as a credential is redacted on every read path,
whether or not a module registered it as a password ([Core: module names as
paths, remote settings migration, sensitive-key names, service
hardening](#core-module-names-as-paths-remote-settings-migration-sensitive-key-names-service-hardening)).
The match on `token` also covered `token id` and `token file`, which name a
credential without holding it.

Those two keys are now excluded from the name match, so their values are
returned by `nscp settings --show` / `--list` and, to a role with
`settings.get`, by `GET /api/v2/settings`:

- `token id` is the public half of an API token (for `CheckProxmox`,
  `user@realm!name`). It is sent with every request and listed by the
  service that issued the token; it is of no use without the secret.
- `token file` is a path. It tells a reader where the secret is stored, not
  what it is; reading the file still takes the file's own permissions.

`token secret`, a bare `token`, and every other name that reads as a
credential stay redacted.

**What to do:** nothing. A role holding `settings.get` already reads every
other non-secret setting; it now reads these two as well.
