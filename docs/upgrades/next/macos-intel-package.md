---
icon: "🍎"
modules: [packaging]
action: none
---
**macOS: an Intel package next to the Apple silicon one.** Nothing to do on an
existing install. Releases now carry two macOS packages, one per processor
architecture, each with a tarball of the same tree:

| Mac | Package | Tarball |
|-----|---------|---------|
| Apple silicon | `NSCP-<version>-macos-arm64.pkg` | `NSCP-<version>-macos-arm64.tar.gz` |
| Intel | `NSCP-<version>-macos-x86_64.pkg` | `NSCP-<version>-macos-x86_64.tar.gz` |

The Apple silicon files keep the names they had. The two packages hold the
same agent, with the same modules, layout, service account and launchd job,
and each is self-contained, so neither needs Homebrew on the target. They are
not interchangeable and there is no universal package: the installer refuses
a package built for the other architecture, so pick the one `uname -m` names
(`arm64` or `x86_64`). See [Installing on
macOS](installing.md#installing-on-macos-pkg).
