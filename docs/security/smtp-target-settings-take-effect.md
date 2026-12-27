---
title: "SMTP client: target credentials and TLS settings now take effect"
fixed_in: 0.30.0
severity: "Low"
modules: [SMTPClient]
action: conditional
---
`SMTPClient` declared the SMTP keys of a target section (`sender`, `recipient`,
`username`, `password`, `security`, `ca`, `ehlo-hostname`,
`insecure-skip-verify`, `allow recipient override`) but never read them, so a
target always ran with the built-in values. Nothing was exposed by this: the
built-in values are the strict ones (`security = starttls`, certificate
verification on, no credentials sent). But the security posture an operator
wrote down was not the one in force, and the protections earlier notices
describe for a credentialed target could not engage for a target configured in
settings, because its `password` was never loaded. Reading the keys changes
that in both directions:

- **Configured credentials now leave the host.** A target's `username` and
  `password` are used for SMTP AUTH against the configured server. They are
  only sent over TLS or STARTTLS: a target with a `password` and
  `security = none` fails with `refusing to send AUTH credentials in clear`.
- **`insecure-skip-verify = true` now disables certificate verification.** A
  target section that carries it, left over from testing or added to get past
  a failure that the `ca` default has since fixed, was verified anyway before
  and is not any more.
- **`security` and `ca` are honoured.** A target that asks for `tls` gets it,
  and one that asks for `none` is no longer upgraded to `starttls`.
- **The request-override guards apply to configured targets.** A target with a
  `password` refuses a request that redirects it (`host=`, `port=`,
  `address=`), changes its transport security (`security=`, `ca=`,
  `insecure-skip-verify=`) or re-addresses the message (`recipient=`,
  `sender=`), unless it opts in with `allow host override` or
  `allow recipient override`. Until now such a request was accepted, because
  no configured credential was in play.

**What to do:** review every `[/settings/SMTP/client/targets/<name>]` section
before upgrading. Remove `insecure-skip-verify = true` unless the server really
has a certificate that cannot be verified, make sure `security` is `starttls`
or `tls` wherever a `password` is set, and leave `allow recipient override` and
`allow host override` off unless callers are meant to choose the addressing or
the server. See the [upgrade note](../setup/upgrading.md).
