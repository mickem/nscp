---
icon: "📤 🔧"
modules: [SMTPClient]
action: conditional
---
**SMTPClient: `${host}` names this machine, and so does EHLO.** A result that reaches the SMTP channel without a host of its own (a schedule without `source =`, a script's `simple_submit`) rendered `${host}` in the subject and body, and `{{host}}` in a `template file`, as an empty string. With no `ehlo-hostname` on the target the agent also announced itself as `EHLO localhost`. The module now has a `hostname` setting in `[/settings/SMTP/client]`, the same as the other clients have, defaulting to `auto` (this computer's name) and accepting the same `${host}`, `${domain}` and address expansions.

A host the result names itself still comes first: the schedule's `source`, or `source-host=` on `submit_smtp`. The `hostname` setting is used only when there is none, both for `${host}` and, unless the target sets `ehlo-hostname`, for the name announced in EHLO.

Check two things after upgrading:

- **A mail server that checks the EHLO name** against DNS now sees this machine's name instead of `localhost`. If that name does not resolve, set `ehlo-hostname` on the target, or `hostname` in `[/settings/SMTP/client]`, to one that does.
- **A template written around the empty host**, for example one that put the host name into the subject by hand, now gets it twice. Remove the hand-written name, or the `source =` added to every schedule as a workaround, which is no longer needed for that purpose.
