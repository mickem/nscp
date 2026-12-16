#!/bin/sh
# Check the certificate renewal units (files/nsclient-cert-renew.service.in and
# files/nsclient-cert-renew.timer) without installing a package (#1645).
#
# What is pinned:
#   - both units verify (systemd-analyze, when it is there);
#   - the service's ExecStart restarts nsclient.service when, and only when,
#     `nscp nrpe make-cert --renew-within` exits 2 ("wrote a certificate"),
#     succeeds on 0 ("nothing to do"), and fails with make-cert's own code on
#     anything else - so a broken renewal leaves the unit failed instead of
#     restarting the agent on a certificate that was never written;
#   - no package script enables the timer: renewing replaces a certificate that
#     `verify mode = peer-cert` clients pin, which is the operator's call.
#
# The ExecStart line is run the way systemd runs it: `$$` unescaped to `$`,
# with stand-ins for nscp and systemctl first on PATH. Needs no root and no
# systemd as PID 1.
set -eu

SERVICE_IN=${1:-files/nsclient-cert-renew.service.in}
TIMER=${2:-files/nsclient-cert-renew.timer}
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/bin" "$WORK/units"
sed -e "s#@NSCP_SBINDIR@#$WORK/bin#g" -e "s#@NSCP_PKGSYSCONFDIR@#/etc/nsclient#g" \
  "$SERVICE_IN" > "$WORK/units/nsclient-cert-renew.service"
cp "$TIMER" "$WORK/units/nsclient-cert-renew.timer"

echo "== the template has nothing left to substitute"
if grep -n '@[A-Z_]*@' "$WORK/units/nsclient-cert-renew.service"; then
  echo "FAIL: a placeholder is not one this test (or CMake's NSCP_* set) renders"
  exit 1
fi
echo "   ok"

# Stand-ins: nscp exits with whatever $NSCP_STUB_RC says, systemctl records
# that it was called and exits with $SYSTEMCTL_STUB_RC.
cat > "$WORK/bin/nscp" <<'STUB'
#!/bin/sh
echo "nscp $*" >> "$STUB_LOG"
exit "${NSCP_STUB_RC:-0}"
STUB
cat > "$WORK/bin/systemctl" <<'STUB'
#!/bin/sh
echo "systemctl $*" >> "$STUB_LOG"
exit "${SYSTEMCTL_STUB_RC:-0}"
STUB
chmod 0755 "$WORK/bin/nscp" "$WORK/bin/systemctl"

if command -v systemd-analyze >/dev/null 2>&1; then
  echo "== the units verify"
  # Only complaints about our own files count: verify also loads the units
  # these are ordered against, and the host's are not ours to fix.
  PROBLEMS=$(cd "$WORK/units" && systemd-analyze verify --man=no \
    "$WORK/units/nsclient-cert-renew.service" "$WORK/units/nsclient-cert-renew.timer" 2>&1 \
    | grep -F "$WORK/units/" || true)
  if [ -n "$PROBLEMS" ]; then
    echo "FAIL: systemd-analyze reported a problem"
    echo "$PROBLEMS"
    exit 1
  fi
  echo "   ok"
else
  echo "== the units verify: skipped (no systemd-analyze)"
fi

echo "== the service runs as root"
if grep -qE '^\s*(User|DynamicUser)=' "$WORK/units/nsclient-cert-renew.service"; then
  echo "FAIL: the renewal must run as root: the service account cannot write the certificate folder"
  exit 1
fi
echo "   ok"

EXEC=$(sed -n 's/^ExecStart=//p' "$WORK/units/nsclient-cert-renew.service")
if [ -z "$EXEC" ] || [ "$(printf '%s\n' "$EXEC" | wc -l)" -ne 1 ]; then
  echo "FAIL: expected exactly one ExecStart= line"
  exit 1
fi
case "$EXEC" in
  "/bin/sh -c '"*"'") ;;
  *)
    echo "FAIL: ExecStart is not the /bin/sh -c '...' form this test knows how to run: $EXEC"
    exit 1
    ;;
esac
# What systemd hands /bin/sh: the quoted script, with $$ unescaped.
SCRIPT=$(printf '%s' "$EXEC" | sed -e "s#^/bin/sh -c '##" -e "s#'\$##" -e 's/\$\$/$/g')

# run_case <make-cert rc> <systemctl rc> <expected exit> <expect restart: yes|no>
run_case() {
  STUB_LOG="$WORK/log"
  : > "$STUB_LOG"
  set +e
  STUB_LOG="$STUB_LOG" NSCP_STUB_RC=$1 SYSTEMCTL_STUB_RC=$2 PATH="$WORK/bin:$PATH" /bin/sh -c "$SCRIPT"
  rc=$?
  set -e
  if [ "$rc" -ne "$3" ]; then
    echo "FAIL: make-cert exit $1, systemctl exit $2: the unit exited $rc, expected $3"
    cat "$STUB_LOG"
    exit 1
  fi
  if ! grep -q '^nscp nrpe make-cert --renew-within ' "$STUB_LOG"; then
    echo "FAIL: ExecStart did not run nscp nrpe make-cert --renew-within"
    cat "$STUB_LOG"
    exit 1
  fi
  if grep -q '^systemctl try-restart nsclient.service$' "$STUB_LOG"; then restarted=yes; else restarted=no; fi
  if [ "$restarted" != "$4" ]; then
    echo "FAIL: make-cert exit $1: restarted=$restarted, expected $4"
    cat "$STUB_LOG"
    exit 1
  fi
}

echo "== nothing to renew: success, no restart"
run_case 0 0 0 no
echo "   ok"
echo "== renewed: the service is restarted"
run_case 2 0 0 yes
echo "   ok"
echo "== renewed but the restart failed: the unit fails"
run_case 2 5 5 yes
echo "   ok"
echo "== make-cert failed: the unit fails with its code, no restart"
run_case 3 0 3 no
run_case 1 0 1 no
echo "   ok"

echo "== no package script enables the timer"
ENABLES=$(grep -nE 'systemctl.*[[:space:]]enable[[:space:]].*nsclient-cert-renew' files/deb/* files/rpm/* 2>/dev/null || true)
if [ -n "$ENABLES" ]; then
  echo "FAIL: the renewal timer is opt-in; a package script enables it:"
  echo "$ENABLES"
  exit 1
fi
echo "   ok"

echo "All certificate renewal unit checks passed."
