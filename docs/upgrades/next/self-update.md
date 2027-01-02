---
icon: "⬆️ 🔒"
modules: [core, packaging]
action: none
---
**`nscp update`: the agent can update itself (experimental).** Nothing to do:
nothing updates unless you run the command or schedule it yourself.
`nscp update` finds the latest release, verifies the release's manifest
against the release signing key built into the agent, downloads the package
for the host (MSI, `.deb`, `.rpm` or `.pkg`), checks its size and SHA-256
against that manifest and, on Windows and macOS, installs it with the
platform's installer. See
[Updating the agent](updating.md) and the
[security notice](../security/notices.md#nscp-update-installs-only-releases-signed-with-the-release-key).

- **`nscp update --check`** only reports whether a newer release exists and
  needs no privileges; `--download-only` fetches and verifies the package
  without installing it.
- **On Linux it downloads and verifies, and does not install.** Installing a
  package there is the package manager's: `nscp update --download-only`
  fetches the verified `.deb` or `.rpm` for `apt-get install` or
  `dnf install`.
- **Packagers can leave it out.** Building with `-DNSCP_SELF_UPDATE=OFF`
  produces an agent without the command, for a distribution that updates the
  agent from its own repository.
- **Scheduling is the operating system's.** Nothing is scheduled by the
  installer or the packages. On Windows and macOS create a scheduled task or
  LaunchDaemon that runs `nscp update` as SYSTEM or root; the page has both.
- **Releases carry two new files,** `NSCP-<version>-manifest.json` and its
  `.sig`. Earlier releases have neither, so `nscp update` cannot install them.
- **Not for installs another tool manages.** Keep updating through winget,
  Chocolatey, Scoop, a package repository or configuration management where
  one of them installed the agent.
- **An older release is never installed on its own;** going back takes
  `--to <version> --allow-downgrade`, and is not possible on Windows, where
  the installer does not install over a newer version.
