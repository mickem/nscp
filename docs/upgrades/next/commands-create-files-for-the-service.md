---
icon: "🔑 🔒"
modules: [core, NRPEClient, WEBServer, IcingaAgent, packaging]
action: conditional
---
**What `nscp` commands create is usable by the account the service runs as.** Nothing to do when the service runs as LocalSystem, the default on Windows, or on a packaged Linux install. An administrator who runs `nscp` is seldom the service, and on Windows a service with an account of its own could be locked out of what a command created for it.

- **Windows:** the commands read the account from the installed service and give it *Modify*, next to SYSTEM and Administrators, on the modern layout's shared folder, generated certificates and keys (`nscp web install`, `nscp nrpe install`, `nscp nrpe make-cert`), the files `nscp icinga-agent import` writes, and the fleet identity `nscp enroll` stores. The private key of a generated CA is left out. An access entry you added to the modern shared folder for the service's account is no longer removed by the next elevated command, and the service no longer logs that the folder is readable by every user because of its own entry.
- **When the account cannot be determined** (the service is not installed, or its account cannot be looked up) nobody is let in on a guess. The command prints a warning that names what it created and the `icacls` command to run once you know the account.
- **After changing the service's account**, run `nscp settings --migrate-layout modern` from an elevated prompt if the modern layout is in use. It moves nothing, and lets the new account into a folder that is still for SYSTEM and Administrators only. A folder with permissions of your own is left as it is, and so is a certificate generated before the change: give the account access to that file yourself, or generate a new one.
- **Linux:** the same commands warn, with the `chown` to run, when the service's account (the owner of `${data-path}`) cannot use what they created, for example because they were run as neither root nor that account.

See [User account](securing.md#user-account) and the [security notice](../security/notices.md#a-windows-service-with-its-own-account-is-let-into-what-nscp-restricts).
