---
title: "OpenSSL 3.5.10 bundled — the Windows builds move off OpenSSL 3.5.9"
fixed_in: next
fixed_in_note: "bundles OpenSSL 3.5.10"
severity: "None reachable through NSClient++"
modules: [packaging]
action: none
advisory:
  id: "Upstream ([OpenSSL](https://github.com/openssl/openssl))"
  cve: "[CVE-2026-84785](https://www.cve.org/CVERecord?id=CVE-2026-84785), [CVE-2026-120666](https://www.cve.org/CVERecord?id=CVE-2026-120666) and the OpenSSL 3.5.10 fixes covered by the earlier 3.5.10 notice"
  severity: "None reachable (all Low upstream)"
  affected: "Windows builds up to 0.28.0 (bundled OpenSSL 3.5.9) carry the affected library, but call none of the affected code"
  summary: "Upstream published OpenSSL 3.5.10 on 1 December 2026; the Windows builds now bundle it, which clears the version-based scanner findings against 3.5.9."
---
Upstream published OpenSSL 3.5.10 on 1 December 2026, a security patch
release on the 3.5 LTS line with thirteen fixes, all rated Low. The
**Windows builds** of NSClient++ move their bundled copy from 3.5.9 to
3.5.10, which clears the findings that vulnerability scanners keying on the
file version of `libssl-3-x64.dll` / `libcrypto-3-x64.dll` raise against
3.5.9.

Eleven of the thirteen were already published in November and are walked
through, one by one, in the
[earlier OpenSSL 3.5.10 notice](#openssl-3510-the-november-2026-upstream-cves-and-the-bundled-openssl-359):
none of them is on a code path NSClient++ calls. The release adds two that
notice does not list, and NSClient++ does not reach either:

| CVE | Upstream issue | Why NSClient++ does not reach it |
|-----|----------------|----------------------------------|
| [CVE-2026-84785](https://www.cve.org/CVERecord?id=CVE-2026-84785) | A QUIC peer sending many small out-of-order `STREAM` fragments makes the receiver buffer reassembly nodes without bound | NSClient++ does not use QUIC; every listener and client speaks TLS over TCP. |
| [CVE-2026-120666](https://www.cve.org/CVERecord?id=CVE-2026-120666) | AES-SIV leaves AAD supplied after the plaintext out of the authentication tag | NSClient++ does not use AES-SIV. Its own encryption is AES-256-GCM (fleet bundles) and AES-256-ECB (Gearman), and upstream states that OpenSSL's own TLS, QUIC and CMS code does not use AES-SIV this way. |

The [1 December 2026 advisory](https://openssl-library.org/news/secadv/20261201.txt)
that announces CVE-2026-120666 also carries three Moderate-severity issues:
[CVE-2026-120665](https://www.cve.org/CVERecord?id=CVE-2026-120665) (ECH
server name verification bypass after a HelloRetryRequest),
[CVE-2026-120667](https://www.cve.org/CVERecord?id=CVE-2026-120667) (heap
overflow re-encoding a cached ASN.1 item above `INT_MAX`) and
[CVE-2026-123780](https://www.cve.org/CVERecord?id=CVE-2026-123780)
(unbounded ECH transcript buffer from repeated ClientHellos). All three
affect only OpenSSL 4.0 and 4.1; upstream states that the 3.5 line is not
affected, so neither 3.5.9 nor 3.5.10 carries them. A scanner that reports
them against the bundled DLLs is matching on the advisory rather than on the
affected versions.

Not affected: the Linux packages (DEB/RPM) link the distribution's OpenSSL
and receive these fixes through ordinary OS updates. The macOS tarball
carries the Homebrew `openssl@3` bottle current when it is built.

**What to do:** upgrade Windows installs to the next release to clear the
scanner findings. No configuration change is needed.
