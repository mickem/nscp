---
icon: "⬆️ 🔒"
modules: [core, packaging]
action: none
---
**`nscp update`: the agent can update itself (experimental).** Nothing to do:
nothing updates unless you run the command or enable the scheduled job.
`nscp update` finds the latest release, verifies the release's manifest
against the release signing key built into the agent, downloads the package
for the host (MSI, `.deb`, `.rpm` or `.pkg`), checks its size and SHA-256
against that manifest and installs it with the platform's installer. See
[Updating the agent](updating.md) and the
[security notice](../security/notices.md#nscp-update-installs-only-releases-signed-with-the-release-key).

- **`nscp update --check`** only reports whether a newer release exists and
  needs no privileges; `--download-only` fetches and verifies the package
  without installing it.
- **Scheduling is the operating system's.** The Linux packages install
  `nsclient-update.timer` (daily, randomised over twelve hours), disabled:
  `systemctl enable --now nsclient-update.timer`. On Windows and macOS create
  a scheduled task or LaunchDaemon that runs `nscp update` as SYSTEM or root;
  the page has both.
- **Releases carry two new files,** `NSCP-<version>-manifest.json` and its
  `.sig`. Earlier releases have neither, so `nscp update` cannot install them.
- **Not for installs another tool manages.** Keep updating through winget,
  Chocolatey, Scoop, a package repository or configuration management where
  one of them installed the agent.
- **An older release is never installed on its own;** going back takes
  `--to <version> --allow-downgrade`.
