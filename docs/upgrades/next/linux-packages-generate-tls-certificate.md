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
host without one gets one on upgrade. Nothing to do.

`nscp nrpe make-cert` itself now hands the file it generates to the service
account, as `nscp nrpe install` already did. Run under `sudo` it used to leave
a key only root could read, which the service could not load.
