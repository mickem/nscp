---
icon: "🔑 🔒"
modules: [core, NRPEClient, WEBServer, IcingaAgent, packaging]
action: conditional
---
**`nscp` commands say when the account the service runs as cannot use what they created.** Nothing to do when the service runs as LocalSystem, the default on Windows, or on a packaged Linux install. An administrator who runs `nscp` is seldom the service, and a service with an account of its own could be locked out of what a command created without anything saying so.

- **Windows:** the commands look up the account of the installed service. When it is not LocalSystem and has no access, they print one line with the `icacls` command that gives it access. This covers the modern layout's shared folder, generated certificates (`nscp web install`, `nscp nrpe install`, `nscp nrpe make-cert`), the files `nscp icinga-agent import` writes, and the fleet identity `nscp enroll` stores. **Nothing is granted automatically:** the access lists the agent writes still name SYSTEM and Administrators only. When the account cannot be determined (the service is not installed, or its account cannot be looked up), the line says why.
- **What you granted yourself stays.** An entry for the service's account on the modern shared folder is no longer removed by the next elevated command, and the service no longer logs that the folder is readable by every user because of it. While the account cannot be determined, a folder an administrator restricted and let single accounts or domain groups into is left as it is, with a warning.
- **Linux:** the same commands warn, with the `chown` to run, when the service's account (the owner of `${data-path}`) cannot use what they created, for example because they were run as neither root nor that account.

If your Windows service runs under an account of its own, give that account access to the shared folder (modern layout), or to `security`, `log`, `fleet` and `cache` in the install folder (legacy layout), in both layouts to the `storage` folder as well, and keep it out of the private key of a CA the agent generated. The commands are in [User account](securing.md#user-account). See also the [security notice](../security/notices.md#an-access-entry-for-the-services-own-account-is-left-in-place).
