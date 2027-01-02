# macOS packaging

The macOS artifacts are built by
[`.github/workflows/build-macos.yml`](../../.github/workflows/build-macos.yml)
on an Apple silicon runner. Unlike Windows (WiX/MSI) and Linux (CPack DEB/RPM),
neither artifact is produced by the build system: both the `.pkg` and the
tarball are assembled from a staged install tree, by Apple's own `pkgbuild` and
`productbuild` and by `tar`.

That is not incidental. A step has to run between `make install` and the package
being sealed — see *Why the bundling pass exists* below — and CPack has no hook
there. `cpack -G TGZ` still works for a local build, but it re-runs the install
rules into its own staging directory and so produces the *unbundled* tree; the
tarball that ships is rolled from the same bundled tree as the `.pkg`, so the
two cannot drift and neither needs Homebrew on the target.

```
make install DESTDIR=stage            absolute install paths (NSCP_*) land under stage/
        │
        ├─► bundle_dylibs.sh          copy in the Homebrew dylibs, rewrite install
        │                             names to @rpath, re-sign
        │
        ├─► pkgbuild                  stage/ + files/macos/scripts/ -> component .pkg
        │      └─► productbuild       + distribution.xml -> the shipped product archive
        │
        └─► tar                       the same bundled tree -> the shipped tarball
```

## Where each piece lives

| Piece | Source | Generated to |
|-------|--------|--------------|
| launchd job | [`files/macos/com.nsclient.nscp.plist.in`](../../files/macos/com.nsclient.nscp.plist.in) | installed into the payload at `/Library/LaunchDaemons` |
| preinstall / postinstall | `files/macos/{pre,post}install.sh.in` | `<build>/files/macos/scripts/` (what `pkgbuild --scripts` takes) |
| uninstaller | [`files/macos/uninstall.sh.in`](../../files/macos/uninstall.sh.in) | installed as `<sbindir>/uninstall-nsclient` |
| product archive | [`files/macos/distribution.xml.in`](../../files/macos/distribution.xml.in) | `<build>/files/macos/distribution.xml` |
| shared values | [`files/macos/pkg.env.in`](../../files/macos/pkg.env.in) | `<build>/files/macos/pkg.env`, sourced by the workflow |

Everything is templated by CMake from the same `NSCP_*` variables the
`install()` rules use, so a build configured with a different
`CMAKE_INSTALL_PREFIX` produces a consistent package rather than one with `/usr/local`
baked into half of it. `pkg.env` exists so the workflow does not have to repeat
the package identifier and the layout in YAML, where the two copies would drift
the first time either changed.

## Why the bundling pass exists

The build links against Homebrew's Boost, OpenSSL, protobuf and Lua, and the
linker records those by absolute path
(`/opt/homebrew/opt/boost/lib/libboost_thread.dylib`). On the build machine that
is fine. In a package it is not: on a Mac without Homebrew the daemon dies at
load time, and on a Mac *with* Homebrew it silently runs against whatever
version that machine happens to have.

[`bundle_dylibs.sh`](bundle_dylibs.sh) copies every non-system dylib into
`lib/nsclient` next to our own private libraries and rewrites the references to
`@rpath`, which the RPATHs CMake already emits resolve. It then **re-signs**
every image it touched: on arm64 a Mach-O without a valid signature cannot be
executed or loaded at all, and `install_name_tool` invalidates the one the
linker produced. An ad-hoc signature satisfies the loader.

The script ends by asserting that no absolute non-system reference is left, so a
library the pass missed fails the build rather than a customer's install.

## Signing and notarization

Without credentials the package is ad-hoc signed, which is enough for the
loader but not for Gatekeeper: a double-click install is blocked and users have
to go through `sudo installer` or right-click → *Open*. That is what a pull
request and a merge to main build.

With the workflow's `sign` input set, three steps are added:

1. every Mach-O in the staged tree is re-signed with the *Developer ID
   Application* certificate, a secure timestamp and the hardened runtime -
   after the bundling pass, because `install_name_tool` invalidates a
   signature, and before the package and the tarball are rolled;
2. `productbuild` signs the product archive with the *Developer ID Installer*
   certificate;
3. `notarytool` submits the package to Apple, and `stapler` attaches the ticket
   so the package also installs on a Mac that is offline.

`nscp` itself is signed with [`nscp.entitlements`](nscp.entitlements), because
the hardened runtime would otherwise stop it loading code it does not ship (the
.NET runtime, an operator's own modules).

The tarball carries the same signed binaries but no ticket: there is nothing to
staple one to.

It needs five repository secrets, and a sixth when the two certificates do
not share a key:

| Secret | What it is |
|--------|-----------|
| `MACOS_CERTIFICATES_P12` | base64 of a `.p12` holding the certificates with their private keys - both, or the *Application* one alone |
| `MACOS_CERTIFICATES_P12_PASSWORD` | the password that `.p12` was exported with |
| `MACOS_INSTALLER_P12` | optional: base64 of a second `.p12`, same password, holding the *Installer* certificate and its key. Apple wants a signing request per certificate, so a set made with `openssl` has two keys, and `openssl` packs one key into a `.p12` |
| `MACOS_NOTARY_KEY` | base64 of the App Store Connect API key (the `.p8` file) |
| `MACOS_NOTARY_KEY_ID` | that key's Key ID |
| `MACOS_NOTARY_ISSUER_ID` | the Issuer ID shown above the key list |

Who sets `sign`:

* **By hand**, to try it on any branch: *Actions → Build macOS package → Run
  workflow*, pick the branch and tick *sign*.
* **The release build**, when the repository variable `MACOS_SIGN` is `true`.
* **Never a pull request**: `build-feature.yml` does not pass the secrets, as
  for the Windows signing.
## The configuration file

The payload carries `nsclient.ini.default`, never `nsclient.ini`
(`files/CMakeLists.txt`). An installer package replaces every file it carries
and has nothing like a `.deb`'s conffiles or an `.rpm`'s `%config`, so a payload
holding `nsclient.ini` put the packaged defaults over the operator's settings on
every upgrade. The post-install script copies the default into place when there
is no `nsclient.ini`; the uninstaller removes the default and keeps
`nsclient.ini` unless `--purge` is given. The package test in the workflow
edits the file, installs again and checks the edit is still there.

## Not done yet

* **Intel / universal builds.** arm64 only. A universal binary would mean
  building against universal dependencies, which Homebrew does not ship.
