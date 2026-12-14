---
icon: "📦"
modules: [packaging]
action: none
---
**A Debian 13 amd64 package.** Releases now carry
`NSCP-<version>-debian-trixie-amd64.deb`, built on Debian 13 (Trixie) for
x64 hosts — Debian 13 itself and distributions based on it, such as Proxmox
VE 9. It joins the Debian 13 arm64 package for Raspberry Pi OS. Nothing to do
on an existing install; the Ubuntu packages are unchanged.

Like the arm64 one, it is built without the .NET SDK, which Debian does not
package, so it ships without the managed (C#) plugin API.
