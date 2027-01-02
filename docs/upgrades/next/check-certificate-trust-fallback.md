---
icon: "🍎"
modules: [CheckSecurity]
action: conditional
---
**`check_certificate` finds the system trust store on macOS.** Nothing to do
on Windows or Linux, or where `ca=` is given. Without `ca=`, the `trusted`
keyword is judged against the default trust locations of the OpenSSL library
the agent uses. The macOS package carries its own OpenSSL, whose default
locations are where Homebrew keeps them, so on a Mac without Homebrew there
was nothing to trust and every certificate read `trusted = 0`. When neither
default location exists on the machine, the check now uses the system bundle
the agent was built for (`/etc/ssl/cert.pem` on macOS).

- **`trusted` can change from 0 to 1** on such a Mac, for certificates issued
  by a public authority. A check that alerts on `trusted = 0` may clear.
- **An explicit choice still wins:** `ca=`, and the `SSL_CERT_FILE` /
  `SSL_CERT_DIR` environment variables when they name something that exists.
