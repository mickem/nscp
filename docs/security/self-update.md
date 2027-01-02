---
title: "`nscp update` installs only releases signed with the release key"
fixed_in: next
severity: "Informational"
modules: [core, packaging]
action: none
---
This release adds `nscp update`, which downloads a release and, on Windows
and macOS, installs it as SYSTEM or root (see
[Updating the agent](../setup/updating.md)). On Linux it downloads and
verifies the package and does not install it. A command
that installs software from the network is a way onto the host for anyone who
can influence what it downloads, so this is what it will and will not accept.

- **The trust anchor is one key.** Each release carries a manifest with the
  SHA-256 and size of every package, signed with the project's Ed25519 release
  key. The public key is compiled into the agent. A manifest that key did not
  sign is refused, and a package whose size or digest differs from the
  manifest is deleted, not installed. The signature covers a fixed prefix in
  front of the manifest, so a signature the key made over anything else cannot
  be replayed as a manifest.
- **Nothing else is trusted.** Not the release listing, not the host the
  package is downloaded from, not TLS: a compromised mirror, a hijacked
  download host or an intercepted connection can make an update fail, but not
  make the agent install something else. A redirect from https to plain http
  is refused.
- **No downgrade.** A release that is not newer than the running agent is not
  installed, and a validly signed manifest of an older release offered under a
  newer version number is refused. Installing an older version takes
  `--to <version> --allow-downgrade` on the command line.
- **What a hostile server can still do** is withhold a release: answer with an
  old one, or not at all. The agent then reports that it is up to date, or
  that the update failed. Monitor the version with `check_nscp_update` against
  a source you trust if that matters to you.
- **The service account cannot steer it.** Neither the key nor the download
  location is read from `nsclient.ini`, which the service account may be
  allowed to write; both come from the build and from the command line of the
  job that runs the update. A package that is to be installed is downloaded into a
  directory only root can enter, or on Windows only SYSTEM and
  Administrators.
- **It can be left out.** An agent built with `-DNSCP_SELF_UPDATE=OFF` does
  not have the command.
- **It is opt-in.** The service never updates itself. Nothing runs
  `nscp update` unless an administrator does, or schedules it; neither the
  installer nor the packages create a scheduled job.

**What to do:** nothing. If you enable scheduled updates, you are trusting
every future release of the project to run as root or SYSTEM on that host
without review: pin a version with `--to`, or point `--url` at a mirror you
publish to after testing, where that is more than you want.
