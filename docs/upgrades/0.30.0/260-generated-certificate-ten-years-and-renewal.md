---
icon: "🔧 📦"
modules: [NRPEServer, NRPEClient, WEBServer, NSCAServer, NSClientServer, CheckMKServer, NCPAServer, packaging]
action: conditional
---
**The generated TLS certificate is valid for ten years, and can be renewed.**
The self-signed certificate NSClient++ generates for its listeners when none is
configured, and the CA `nscp nrpe install` generates, were valid for one year.
Nothing renewed them, so a year after the install every client that verifies
the agent's certificate (`verify mode = peer-cert`) refused it (#1645). What is
generated now is valid for ten years. An upgrade does not replace a
certificate that is already there: a host installed with an earlier version
keeps its one-year certificate.

- **Listeners warn before it expires.** NRPE, NSCA, NSClient, check_mk, NCPA
  and the web server log a warning at start-up when their certificate has
  expired or expires within 30 days, naming the command that renews it.
- **`nscp nrpe make-cert` gained `--days` and `--renew-within`.** `--days` sets
  the validity (1-36500, default 3650). `--renew-within N` generates a missing
  certificate, replaces one NSClient++ generated that expires within N days,
  and keeps everything else - including any certificate you installed,
  whatever its date. It exits 2 when it wrote a certificate (restart the
  service to serve it) and 0 when nothing needed doing.
- **A renewal timer, off by default.** The Linux packages install
  `nsclient-cert-renew.timer`, which runs `make-cert --renew-within 60` daily
  and restarts the service when it renewed. Enable it with
  `systemctl enable --now nsclient-cert-renew.timer` where no client pins the
  certificate.

**What to do:** nothing on a host whose clients use the default
`verify mode = none`. On a host installed with an earlier version whose
clients verify the generated certificate, replace it with a ten-year one
before it expires, and copy the new certificate to those clients:

```
sudo nscp nrpe make-cert --renew-within 365
sudo systemctl restart nsclient
```

On Windows, run `nscp nrpe make-cert --renew-within 365` from an elevated
prompt and restart the service. `check_certificate file=/etc/nsclient/security/certificate.pem` monitors its
expiry. See [File layout](../concepts/file-layout.md#expiry-and-renewal).
