#!/bin/sh
# Check the self-update units (files/nsclient-update.service.in and
# files/nsclient-update.timer) without installing a package.
#
# What is pinned:
#   - both units verify (systemd-analyze, when it is there);
#   - the service runs `nscp update` as root, directly - no shell, and no
#     option that would take its trust anchor or its source from somewhere the
#     service account can write;
#   - nothing sandboxes it: the package's maintainer scripts run inside it;
#   - no package script enables the timer (replacing the agent unattended is
#     the operator's call), and removing the package disables it.
#
# Needs no root and no systemd as PID 1.
set -eu

SERVICE_IN=${1:-files/nsclient-update.service.in}
TIMER=${2:-files/nsclient-update.timer}
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

mkdir -p "$WORK/bin" "$WORK/units"
sed -e "s#@NSCP_SBINDIR@#$WORK/bin#g" "$SERVICE_IN" > "$WORK/units/nsclient-update.service"
cp "$TIMER" "$WORK/units/nsclient-update.timer"
printf '#!/bin/sh\nexit 0\n' > "$WORK/bin/nscp"
chmod 0755 "$WORK/bin/nscp"

echo "== the template has nothing left to substitute"
if grep -n '@[A-Z_]*@' "$WORK/units/nsclient-update.service"; then
  echo "FAIL: a placeholder is not one this test (or CMake's NSCP_* set) renders"
  exit 1
fi
echo "   ok"

if command -v systemd-analyze >/dev/null 2>&1; then
  echo "== the units verify"
  # Only complaints about our own files count: verify also loads the units
  # these are ordered against, and the host's are not ours to fix.
  PROBLEMS=$(cd "$WORK/units" && systemd-analyze verify --man=no \
    "$WORK/units/nsclient-update.service" "$WORK/units/nsclient-update.timer" 2>&1 \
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

echo "== the service runs as root and is not sandboxed"
if grep -qE '^\s*(User|DynamicUser|ProtectSystem|ProtectHome|ReadOnlyPaths|NoNewPrivileges|PrivateTmp)=' "$WORK/units/nsclient-update.service"; then
  echo "FAIL: the update runs the package manager and its maintainer scripts: it needs root and the real system"
  exit 1
fi
echo "   ok"

echo "== it runs nscp update, and nothing else"
EXEC=$(sed -n 's/^ExecStart=//p' "$WORK/units/nsclient-update.service")
if [ "$EXEC" != "$WORK/bin/nscp update" ]; then
  echo "FAIL: expected ExecStart to be exactly '<sbindir>/nscp update', got: $EXEC"
  exit 1
fi
echo "   ok"

echo "== the timer spreads hosts out and catches up after downtime"
grep -qE '^RandomizedDelaySec=' "$WORK/units/nsclient-update.timer" || { echo "FAIL: no RandomizedDelaySec"; exit 1; }
grep -qE '^Persistent=true' "$WORK/units/nsclient-update.timer" || { echo "FAIL: not Persistent"; exit 1; }
echo "   ok"

echo "== no package script enables the timer, and removal disables it"
ENABLES=$(grep -nE 'systemctl.*[[:space:]]enable[[:space:]].*nsclient-update' files/deb/* files/rpm/* 2>/dev/null || true)
if [ -n "$ENABLES" ]; then
  echo "FAIL: the update timer is opt-in; a package script enables it:"
  echo "$ENABLES"
  exit 1
fi
for script in files/deb/prerm files/rpm/preuninstall.sh.in; do
  grep -q 'systemctl disable --now nsclient-update.timer' "$script" || { echo "FAIL: $script does not disable the timer on removal"; exit 1; }
done
echo "   ok"

echo "All self-update unit checks passed."
