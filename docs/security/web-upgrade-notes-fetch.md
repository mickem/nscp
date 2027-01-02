---
title: "Web UI: the browser may fetch the upgrade notes from nsclient.org"
fixed_in: next
severity: "Informational"
modules: [WEBServer]
action: none
---
Until now the bundled web UI talked to the agent and to nothing else, and the
`Content-Security-Policy` the web server sends said so: `connect-src 'self'`.
The new *Upgrade notes* page compares the version the agent runs with the
published upgrade notes, and those live on the documentation site. The policy
therefore now reads `connect-src 'self' https://nsclient.org`.

What that does and does not open:

- **The agent makes no outbound connection.** The request is made by the
  browser of whoever is logged in to the web UI; a host that cannot reach the
  internet is unaffected.
- **It happens when the dashboard or the page is opened,** by a logged-in
  user, without a click. *Stop downloading it in this browser* on the
  *Upgrade notes* page turns it off; that is remembered in the browser
  (`localStorage`), so it is a choice per browser and not per agent.
- **What the request carries.** A `GET` for `https://nsclient.org/upgrades.json`
  without cookies, without the session token and without a referrer. As every
  request from one site to another does, it carries an `Origin` header: the
  scheme, host name and port the web UI was opened on. The agent's version and
  its module list are compared in the browser and are not sent.
- **What comes back is data.** The file is validated against a fixed shape and
  its Markdown is rendered as text and elements; HTML in it is dropped, not
  inserted. `script-src` is unchanged, so the host can serve the UI no code.

**What to do:** nothing required. Where browsers must not tell nsclient.org
which address they reach an agent on, turn the download off in each browser as
above - or, for everyone at once, have a reverse proxy in front of the agent
send its own `Content-Security-Policy` with `connect-src 'self'`, which the
browser enforces and which leaves the card saying the notes could not be
downloaded.
