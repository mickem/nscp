---
icon: "🔧"
modules: [WEBServer]
action: none
---
**`nscp web install` respects a disabled `admin`.** Nothing to do. Where `disable admin user = true` is set, running it
again without `--password` generated a password, wrote it to `/settings/default` (which `check_nt` uses) and printed a
login that the server then refused. It now sets no password there and says that `admin` is disabled. With `--password`
the password is stored as before, but the command no longer presents it as a login. Neither form enables `admin` again:
for that, give it a password with `nscp web password --set <password> --only-web` first, then set `disable admin user =
false`.
