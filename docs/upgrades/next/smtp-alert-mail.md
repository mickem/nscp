---
icon: "✉️"
modules: [SMTPClient]
action: conditional
---
**SMTPClient: a readable mail by default, several recipients, and `nscp smtp test`.** A target that names no template now sends a built-in mail instead of `Hello, this is %source% reporting %message%!`: the check, the host and the status in a coloured title, the check's output, and a table of its performance data with the thresholds. It is HTML with a plain-text alternative. The default subject is `[NSClient++] ${alias} on ${host} is ${status}` (it was `[NSClient++] %source%`), so a mail says what state the check is in before it is opened.

What else is new:

| Setting or command | What it does |
|--------------------|--------------|
| `recipient = a@example.com, b@example.com` | Several recipients. Every address gets the same mail; one address the server refuses fails the mail for all of them. |
| `format = text` | Sends the plain text alone. The default, `html`, sends HTML with the text beside it. |
| `template file` ending in `.html` | An HTML body: values are escaped, and a plain-text alternative is sent with it. |
| `text template file` | A Mustache template for that plain-text alternative; without it the text is the HTML with its tags removed. A setting of the target only, like `template file`. |
| `hostname` (in `/settings/SMTP/client`) | What `${host}` is. Defaults to the computer's name. |
| `nscp smtp test [--target name]` | Sends a sample alert through a configured target and reports whether the server took it. **Send test mail** in the web interface does the same. |

Check these if you already send mail with SMTPClient:

| What changed | Who is affected | To keep the old behaviour |
|--------------|-----------------|---------------------------|
| The default body is the built-in mail. | A target that does not set `template` or `template file`. A target that sets either is unchanged. | `template = Hello, this is %source% reporting %message%!` |
| The default subject names the host and the status. | A target that does not set `subject`, and any mail rule that matches the whole subject. A rule matching the `[NSClient++]` prefix still matches. | `subject = [NSClient++] %source%` |
| `${host}` is the computer's name for a scheduled check's mail. It used to be empty there, and the EHLO name `localhost`. | A mail server that checks the EHLO name, and a template that worked around the empty host. | Set `hostname`, or `ehlo-hostname` on the target. |
| A comma or a semicolon in `recipient` separates addresses. | Nobody on purpose: such a value was refused by the server before. | — |
| Bodies are sent quoted-printable, and every mail carries `Auto-Submitted: auto-generated`. | Anything that reads the raw message rather than the decoded one: `=` arrives as `=3D` and long lines are wrapped on the wire. Mail clients show the same text as before. | — |

See [`submit_smtp`](../reference/client/SMTPClient.md#submit_smtp) for the built-in templates, which are the starting point for a template of your own.
