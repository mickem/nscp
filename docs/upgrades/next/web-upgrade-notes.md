---
icon: "🆕 🔒"
modules: [WEBServer]
action: none
---
**The web UI shows what an upgrade would change for this agent.** Nothing to do. *Upgrade notes* in the menu, and a
card on the dashboard, list the notes of this page between the version the agent runs and a newer one, narrowed to
the modules it has enabled, with switches for what needs action and what is security-relevant. The list is
`https://nsclient.org/upgrades.json`, downloaded by your browser and not by the agent; *Stop downloading it in this
browser* on the page turns that off, and is remembered per browser. To allow that request the web server's `Content-Security-Policy` now
reads `connect-src 'self' https://nsclient.org`. A reverse proxy that replaces the header with a stricter one, or a
browser without a way out to the internet, leaves the card saying the notes could not be downloaded; everything else
works as before. See the
[security notice](../security/notices.md#web-ui-the-browser-may-fetch-the-upgrade-notes-from-nsclientorg).
