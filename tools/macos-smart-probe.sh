#!/bin/bash
# SPDX-FileCopyrightText: 2004-2026 Michael Medin
# SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only
#
# Runs check_smart's macOS reader against the drives of this Mac, without
# building the agent. For a Mac the package does not run on (Intel, an older
# macOS) but whose drive is worth a test - a SATA one above all, which no
# Apple silicon Mac has built in.
#
# It downloads the reader and the decoders (modules/CheckDisk/smart_data.* and
# smart_source_darwin.*, which need nothing but the C++ library and Apple's
# frameworks), compiles them with a small program that prints every field,
# runs it and writes a report to the Desktop. Nothing is installed; the only
# requirement is Apple's command line tools (it says how to get them).
#
#   bash macos-smart-probe.sh            as yourself
#   bash macos-smart-probe.sh --sudo     also as root (asks for your password)
#   NSCP_REF=<commit or branch> bash macos-smart-probe.sh
#
# The serial numbers are compared here and left out of the report.

set -u

REF="${NSCP_REF:-9fb33aec7f1182f9a55eeeb9bfbef2a2711cbe5c}"
BASE="https://raw.githubusercontent.com/mickem/nscp/${REF}/modules/CheckDisk"
WITH_SUDO=0
[ "${1:-}" = "--sudo" ] && WITH_SUDO=1

if [ "$(uname -s)" != "Darwin" ]; then
  echo "This runs on macOS only." >&2
  exit 1
fi
# The compiler has to start, not merely be there: an Xcode older than this
# macOS is still selected after an upgrade and dies on a library that is gone.
# Apple's standalone command line tools are used instead when they are
# installed, for this run only (DEVELOPER_DIR), and asked for when not.
CLT="/Library/Developer/CommandLineTools"
if ! clang++ --version > /dev/null 2>&1; then
  if [ -x "${CLT}/usr/bin/clang++" ] && DEVELOPER_DIR="$CLT" clang++ --version > /dev/null 2>&1; then
    echo "The selected Xcode does not run on this macOS; using ${CLT} instead."
    export DEVELOPER_DIR="$CLT"
  else
    echo "No working compiler: Apple's command line tools are needed."
    if [ -d /Applications/Xcode.app ]; then
      echo "(The Xcode in /Applications is too old for this macOS and is left alone.)"
    fi
    echo "Starting their installer; follow the dialog, and run this script again when"
    echo "it has finished. If no dialog appears, download \"Command Line Tools for Xcode\""
    echo "for this macOS version from https://developer.apple.com/download/all/ instead."
    # With a broken Xcode selected the installer only offers itself once the
    # selection is cleared, which needs root; try without first.
    xcode-select --install 2>&1 || true
    exit 1
  fi
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/nscp-smart-probe.XXXXXX")" || exit 1
REPORT="${HOME}/Desktop/smart-probe-report.txt"
[ -d "${HOME}/Desktop" ] || REPORT="${WORK}/smart-probe-report.txt"
cd "$WORK" || exit 1

echo "Downloading the reader (${REF}) ..."
for f in smart_data.hpp smart_data.cpp smart_source_darwin.hpp smart_source_darwin.cpp; do
  if ! curl -fsSL "${BASE}/${f}" -o "$f"; then
    echo "Could not download ${BASE}/${f}" >&2
    exit 1
  fi
done

cat > probe.cpp <<'EOF'
// Prints what check_smart's reader makes of every drive, one field a line.
#include <cstdio>
#include <exception>
#include <iostream>
#include <vector>

#include "smart_data.hpp"
#include "smart_source_darwin.hpp"

// Every page the plug-in handed back, before the reader decodes it. The serial
// number and the world wide name are blanked in IDENTIFY.
static void dump(const char *call, IOReturn result, const std::vector<unsigned char> &page) {
  std::vector<unsigned char> bytes = page;
  const std::string name = call;
  if (name == "GetATAIdentifyData") {
    for (std::size_t i = 20; i < 40 && i < bytes.size(); ++i) bytes[i] = 'x';
    for (std::size_t i = 216; i < 224 && i < bytes.size(); ++i) bytes[i] = 0;
  }
  // The buffers have room to spare; what follows the last byte that is set
  // says nothing.
  std::size_t end = bytes.size();
  while (end > 1 && bytes[end - 1] == 0) --end;
  const std::size_t shown = name.find("LogAtAddress") != std::string::npos ? end : (end < 512 ? end : 512);
  std::printf("PAGE %s result=0x%08x bytes=%zu shown=%zu\n", call, static_cast<unsigned>(result), bytes.size(), shown);
  for (std::size_t i = 0; i < shown; i += 16) {
    std::printf("  %04zx:", i);
    for (std::size_t j = i; j < i + 16 && j < shown; ++j) std::printf(" %02x", bytes[j]);
    std::printf("\n");
  }
}

int main(int argc, char **argv) {
  if (argc > 1 && std::string(argv[1]) == "--pages") smart_check::darwin_source::set_page_observer(dump);
  std::vector<smart_check::smart_drive> drives;
  try {
    drives = smart_check::read_drives();
  } catch (const std::exception &e) {
    std::cout << "READER FAILED: " << e.what() << "\n";
    return 2;
  }
  std::cout << "drives: " << drives.size() << "\n";
  for (const smart_check::smart_drive &d : drives) {
    std::cout << "\nDRIVE " << d.drive << "\n"
              << "  summary                : " << d.get_summary() << "\n"
              << "  model                  : [" << d.model << "]\n"
              << "  serial                 : [" << d.serial << "]\n"
              << "  firmware               : [" << d.firmware << "]\n"
              << "  protocol               : " << d.protocol << "\n"
              << "  media                  : " << d.media << "\n"
              << "  source                 : " << d.source << "\n"
              << "  smart_state            : " << smart_check::to_string(d.state) << "\n"
              << "  error                  : " << d.error << "\n"
              << "  health                 : " << smart_check::to_string(d.health) << "\n"
              << "  temperature            : " << d.temperature << "\n"
              << "  power_on_hours         : " << d.power_on_hours << "\n"
              << "  power_cycles           : " << d.power_cycles << "\n"
              << "  wear                   : " << d.wear << "\n"
              << "  available_spare        : " << d.available_spare << "\n"
              << "  data_written           : " << d.data_written << "\n"
              << "  data_read              : " << d.data_read << "\n"
              << "  reallocated_sectors    : " << d.reallocated_sectors << "\n"
              << "  reallocation_events    : " << d.reallocation_events << "\n"
              << "  pending_sectors        : " << d.pending_sectors << "\n"
              << "  uncorrectable          : " << d.uncorrectable << "\n"
              << "  reported_uncorrectable : " << d.reported_uncorrectable << "\n"
              << "  crc_errors             : " << d.crc_errors << "\n"
              << "  media_errors           : " << d.media_errors << "\n"
              << "  unsafe_shutdowns       : " << d.unsafe_shutdowns << "\n"
              << "  critical_warning       : " << d.critical_warning << "\n"
              << "  failing_attributes     : " << d.get_failing_attributes() << " " << d.get_failing_list() << "\n"
              << "  attributes             : " << d.attributes.size() << "\n";
    if (!d.attributes.empty()) std::cout << "    ID  NAME  FLAGS VALUE WORST THRESH RAW\n";
    for (const smart_check::smart_attribute &a : d.attributes) {
      std::cout << "    " << a.id << "\t" << a.name << "\t0x" << std::hex << a.flags << std::dec << "\t" << a.current << "\t" << a.worst << "\t" << a.threshold
                << "\t" << a.raw
                << (a.failing_now() ? "\tFAILING_NOW" : "") << "\n";
    }
  }
  return 0;
}
EOF

echo "Compiling ..."
if ! clang++ -std=c++17 -O1 -Wall -I. probe.cpp smart_data.cpp smart_source_darwin.cpp \
  -framework CoreFoundation -framework IOKit -o smart_probe 2> compile.log; then
  echo
  echo "The reader did not compile on this Mac. Send this back:"
  echo "----------------------------------------------------------------"
  sw_vers
  clang++ --version | head -2
  head -40 compile.log
  echo "----------------------------------------------------------------"
  echo "(kept in ${WORK})"
  exit 1
fi

{
  echo "nscp macOS SMART probe, reader at ${REF}"
  date -u "+%Y-%m-%dT%H:%M:%SZ"
  echo
  echo "===== system ====="
  sw_vers
  echo "model:    $(sysctl -n hw.model)"
  echo "arch:     $(uname -m)"
  clang++ --version | head -1
  [ -s compile.log ] && { echo "compiler warnings:"; cat compile.log; }
  echo
  echo "===== registry: who offers SMART ====="
  ioreg -l -w 0 | grep -E '"(NVMe )?SMART Capable"' | sed 's/^[ |]*//'
  echo
  echo "===== the reader, as $(id -un) (uid $(id -u)) ====="
  ./smart_probe
  echo "exit code: $?"
  if [ "$WITH_SUDO" = 1 ]; then
    echo
    echo "===== the reader, as root ====="
    sudo ./smart_probe
    echo "exit code: $?"
  fi
  echo
  echo "===== the pages the plug-in returned, before decoding ====="
  ./smart_probe --pages | grep -E '^PAGE |^  [0-9a-f]{4}:'
  echo
  echo "===== the reader, three more times (same answer each time?) ====="
  ./smart_probe > run1.txt 2>&1
  same=yes
  for i in 2 3 4; do
    ./smart_probe > "run${i}.txt" 2>&1
    # The temperature may move between two runs; nothing else should.
    if ! diff <(grep -v -e temperature -e summary -e '^    19[04]' run1.txt) <(grep -v -e temperature -e summary -e '^    19[04]' "run${i}.txt") > /dev/null; then same=no; fi
  done
  echo "stable apart from temperature: ${same}"
  echo
  echo "===== what macOS itself says (system_profiler) ====="
  system_profiler SPSerialATADataType SPNVMeDataType 2> /dev/null |
    grep -E '^ {8}[^ ].*:$|Model:|Revision:|Serial Number:|Medium Type:|S\.M\.A\.R\.T\. status:|BSD Name: disk[0-9]+$|Physical Interconnect:'
  echo
  echo "===== smartctl ====="
  if command -v smartctl > /dev/null 2>&1; then
    for disk in $(./smart_probe | awk '/^DRIVE /{d=$2} /smart_state +: available/{print d}'); do
      echo "--- smartctl -a ${disk} ---"
      smartctl -a "$disk"
    done
  else
    echo "smartctl is not installed. The comparison above (model, firmware, serial, SMART status)"
    echo "still stands; for the attribute values too, install smartmontools"
    echo "(https://www.smartmontools.org, or 'brew install smartmontools') and run this again."
  fi
} > report.raw 2>&1

# Compare the serial numbers here, then take them out of what is sent on.
{
  echo
  echo "===== serial numbers (compared here, not included) ====="
  serials="$(grep -E '^  serial +: \[' report.raw | sed -E 's/^  serial +: \[(.*)\]$/\1/' | sort -u)"
  if [ -z "$serials" ]; then
    echo "the reader reported no serial number"
  else
    profiler="$(system_profiler SPSerialATADataType SPNVMeDataType 2> /dev/null | grep 'Serial Number:')"
    while IFS= read -r serial; do
      [ -z "$serial" ] && continue
      if printf '%s\n' "$profiler" | grep -qF -- "$serial"; then
        echo "a serial of ${#serial} characters: matches system_profiler"
      else
        echo "a serial of ${#serial} characters: NOT found in system_profiler"
      fi
    done <<< "$serials"
  fi
} >> report.raw

cp report.raw "$REPORT"
serials="$(grep -E '^  serial +: \[' report.raw | sed -E 's/^  serial +: \[(.*)\]$/\1/' | sort -u)"
profiler_serials="$(system_profiler SPSerialATADataType SPNVMeDataType 2> /dev/null | sed -n 's/^ *Serial Number: *//p')"
printf '%s\n%s\n' "$serials" "$profiler_serials" | while IFS= read -r serial; do
  [ ${#serial} -lt 4 ] && continue
  escaped="$(printf '%s' "$serial" | sed 's/[][\.*^$/]/\\&/g')"
  sed -i '' "s/${escaped}/<serial>/g" "$REPORT"
done

cat "$REPORT"
echo
echo "================================================================"
echo "Report written to: ${REPORT}"
echo "Serial numbers are replaced by <serial> in it. Send that file back."
echo "The build is in ${WORK} and can be deleted."
