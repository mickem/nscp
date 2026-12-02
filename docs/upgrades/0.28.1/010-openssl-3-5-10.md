---
icon: "🔒"
modules: [packaging]
action: none
---
**The bundled OpenSSL is updated from 3.5.9 to 3.5.10** in the Windows
builds, picking up the thirteen Low-severity fixes of the 1 December 2026
upstream security release on the 3.5 LTS line. None of them is on a code
path NSClient++ calls: they are in QUIC, DANE, CMS / PKCS#7, AES-SIV /
AES-GCM-SIV, the Suite B certificate flag and a `PEM_X509_INFO_read_bio_ex()`
calling pattern the agent does not use. The update clears the version-based
finding that vulnerability scanners raise against `libssl-3-x64.dll` /
`libcrypto-3-x64.dll` 3.5.9. No configuration change is needed. The Linux
packages link the distribution's OpenSSL and are unaffected; the macOS
tarball carries the Homebrew `openssl@3` current at build time. See the
[security notice](../security/notices.md#openssl-3510-bundled-the-windows-builds-move-off-openssl-359).
