---
icon: "📤 🔧 🔒"
modules: [SMTPClient]
action: conditional
---
**SMTPClient: the keys of a target section now take effect.** Only setups that configure SMTP targets under `[/settings/SMTP/client/targets/<name>]` (including `default`) are affected. The client declared the SMTP keys of a target but never read them, so the agent logged `Key 'sender' in [...] is not used by any loaded module` and sent every message with the built-in values: from and to `nscp@localhost`, the default subject and body, `security = starttls`, no SMTP AUTH, and certificate verification on. Only the keys every client target has (`address`, `host`, `port`, `timeout`, `retries` and `allow host override`) were read.

These keys are now read from the target section, so whatever is configured there is used from the first submission after the upgrade:

| Key | What changes |
|-----|--------------|
| `sender`, `recipient` | Mail goes from and to the configured addresses. |
| `subject`, `template` | The configured templates are used. |
| `username`, `password` | The agent authenticates with the configured account. |
| `security` | The configured mode is used: `tls`/`ssl`, `starttls` or `none`. |
| `ca`, `ehlo-hostname` | The configured CA bundle and EHLO name are used. |
| `insecure-skip-verify` | If set to `true`, the server certificate is no longer verified. |
| `allow recipient override` | If set to `true`, a request may now choose `recipient=` and `sender=` while the target's configured credentials are used. |

A target whose `password` is now read also counts as carrying credentials, which it never did before. Two things that used to go through are therefore refused:

- **A request that changes where or how the configured credentials are sent.** With a `password` on the target, a `submit_smtp` call (a handler, a script, a REST query) that names `recipient=` or `sender=` fails with `The configured target '<name>' carries credentials, so the message addressing cannot be changed by the request`, unless the target sets `allow recipient override = true`. One that names `host=`, `port=`, `address=`, `security=`, `ca=` or `insecure-skip-verify=` with a value other than the target's is refused the same way, unless the target sets `allow host override = true`. Before, the password was never loaded, so these calls were sent, without authentication. Put the addresses on the target (one target per recipient, selected with `target=`), or opt in.
- **A `password` together with `security = none`.** The submission fails with `refusing to send AUTH credentials in clear` instead of going out unauthenticated. Use `starttls` or `tls`, or remove the credentials for a relay that needs none.

Before upgrading, review your target sections: remove keys that were only there as experiments, and check `password`, `security`, `insecure-skip-verify` and `allow recipient override` in particular. These were ignored before and now change how the mail is sent, and whether a request that overrides the target is accepted. See the [security notice](../security/notices.md#smtp-client-target-credentials-and-tls-settings-now-take-effect).
