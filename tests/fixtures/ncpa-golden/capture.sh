#!/bin/sh
# Records the answers of a real NCPA agent for the requests a standard host
# sends, so the NCPAServer module can be compared against them. Usage:
#   capture.sh https://127.0.0.1:5693 <token> <output dir>
# The agent is the pinned NCPA release (see README.md) with its stock ncpa.cfg.
set -eu
BASE=$1
TOKEN=$2
OUT=$3
get() { # name path [query]
  curl -sk "$BASE/api/$2?token=$TOKEN${3:+&$3}" > "$OUT/$1.json"
  echo >> "$OUT/$1.json"
}
get root-keys ""                       # reduced to its keys below
get cpu "cpu"
get cpu-percent "cpu/percent"
get cpu-percent-check "cpu/percent" "check=1&warning=80&critical=90"
get cpu-percent-check-avg "cpu/percent" "check=1&warning=80&critical=90&aggregate=avg"
get cpu-count-check "cpu/count" "check=1"
get cpu-user-check "cpu/user" "check=1&aggregate=avg"
get cpu-check "cpu" "check=1"
get memory "memory"
get memory-virtual "memory/virtual"
get memory-virtual-check "memory/virtual" "check=1&warning=80&critical=90"
get memory-virtual-check-units-G "memory/virtual" "check=1&warning=80&critical=90&units=G"
get memory-virtual-used-check-units-Gi "memory/virtual/used" "check=1&units=Gi"
get memory-virtual-total-check "memory/virtual/total" "check=1"
get memory-swap "memory/swap"
get memory-swap-check "memory/swap" "check=1&warning=50&critical=80"
get system "system"
get system-uptime-check "system/uptime" "check=1"
get system-uptime-check-warn "system/uptime" "check=1&warning=@60:120"
get system-agent-version-check "system/agent_version" "check=1"
get system-time-check "system/time" "check=1"
get user "user"
get user-count-check "user/count" "check=1&warning=5&critical=10"
get user-list-check "user/list" "check=1"
get error-missing-node "nosuchnode"
get error-missing-node-check "nosuchnode" "check=1"
get error-missing-child "cpu/nosuchchild"
get error-missing-child-check "cpu/nosuchchild" "check=1"
get error-bad-range-check "cpu/percent" "check=1&warning=abc"
curl -sk "$BASE/api/cpu/percent?token=wrong" > "$OUT/error-bad-token.json"; echo >> "$OUT/error-bad-token.json"
get delta-literal-false-check "cpu/count" "check=1&delta=False"
get memory-virtual-check-no-default-units "memory/virtual/total" "check=1&units=k"
get cpu-percent-check-sum "cpu/percent" "check=1&aggregate=sum"
get cpu-idle-check "cpu/idle" "check=1&warning=10:"
get root-check "" "check=1"
get plugins "plugins"
get range-inside-check "cpu/count" "check=1&warning=@1:1000"
get range-open-low-check "cpu/count" "check=1&critical=1000:"
get unit-override-check "cpu/count" "check=1&unit=things"
get title-check "cpu/count" "check=1&title=My+title&perfdata_label=mylabel"
