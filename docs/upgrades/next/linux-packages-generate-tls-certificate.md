---
icon: "📦 🔧"
modules: [packaging, NRPEServer, WEBServer]
action: none
---
**The Linux packages generate the TLS certificate.** NRPE and the web server
serve `${certificate-path}/certificate.pem` (`/usr/lib/nsclient/security/` on a
packaged install), which NSClient++ generates when it is missing. The service
runs as `nsclient` and cannot write that directory, so on Linux the certificate
was generated only by running `nscp nrpe install` or `nscp web install` as root.
A host configured any other way, such as configuration management writing
`nsclient.ini`, logged `Cannot write to the certificate folder` and failed every
NRPE TLS handshake.

The DEB and RPM install scripts now run `nscp nrpe make-cert` as root, which
generates the certificate and hands it to the service account. They never
overwrite one: an upgrade, or a host with its own certificate, keeps it, and a
host without one gets one on upgrade. Nothing to do. If the certificate could
not be generated or handed over, the install script says so and prints the
command that repairs it.

`nscp nrpe make-cert` itself now hands the file it generates to the service
account, as `nscp nrpe install` already did. Run under `sudo` it used to leave
a key only root could read, which the service could not load. A key left that
way by an earlier version is repaired by upgrading: `make-cert`, and so the
install scripts, hand an existing certificate that only root can read to the
service account instead of stopping at "already exists". A certificate that is
readable by others is left exactly as it is. `nscp nrpe make-cert --if-missing`
reports success, rather than an error, when the certificate is already there.
