// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/mutex.hpp>
#include <cctype>
#include <ctime>
#include <functional>
#include <string>

namespace nscapi {
class core_wrapper;
namespace facts {
class response;
}
}  // namespace nscapi

namespace host_facts {

// A distribution's own description of itself: /etc/os-release, field by field.
// All empty where there is no such file, as on Windows.
struct os_release {
  std::string name;              // NAME, e.g. "Ubuntu"
  std::string id;                // ID, e.g. "ubuntu"
  std::string id_like;           // ID_LIKE as written, e.g. "rhel centos fedora"
  std::string version;           // VERSION, e.g. "24.04.1 LTS (Noble Numbat)"
  std::string version_id;        // VERSION_ID, e.g. "24.04"
  std::string version_codename;  // VERSION_CODENAME, e.g. "noble"
  std::string pretty_name;       // PRETTY_NAME, e.g. "Ubuntu 24.04.1 LTS"
};

// The time zone the host is set to. The offset is that of standard time, never
// the one in force: an inventory must not change twice a year by itself.
struct time_zone {
  std::string name;             // "Europe/Stockholm"; on Windows the key name, "W. Europe Standard Time"
  std::string standard;         // what the OS calls standard time, e.g. "CET" (localized on Windows)
  std::string daylight;         // and daylight time, e.g. "CEST"; the same as `standard` in a zone without it
  bool has_utc_offset = false;  // 0 is an offset, so unknown needs saying
  long utc_offset_minutes = 0;  // east of UTC is positive
};

// Host facts: the small, static description of a machine that CheckSystem
// collects once - what OS it runs, how big it is, what it runs on and who
// made it.
//
// One gather, two destinations, and the split is deliberate:
//
//  - **Tags** (publish_tags) carry the handful an operator selects a *group*
//    of hosts on: os_name, os_version, os_family, arch, virtualization. They
//    are flat, always published, and they are what the fleet state report
//    actually uploads today.
//  - **Fact sets** (publish_facts) carry the inventory: the same OS fields
//    plus the host's domain and join state, and a `hardware` set with the
//    vendor, model, size and SMBIOS system UUID. These are opt-in per set, because an inventory is data an operator
//    did not necessarily agree to ship, and they travel as a document the
//    core stores rather than as a flat string a selector matches.
//
// Both CheckSystem modules (Windows and unix) fill the same struct and publish
// it through the same two functions below, so a fact means exactly the same
// thing on every host in a mixed fleet - the rule that already governs metric
// labels. The platform-specific gathering lives in each module
// (`system_facts.hpp`); everything that decides a *value* is here, shared and
// unit-tested, because two independent mappings would drift into
// `x86_64` on one platform and `amd64` on the other.
//
// A fact that could not be determined stays empty (or zero) and is not
// published at all: "the tag is absent" is the contract for unknown, rather
// than a tag reading "unknown" that a selector would have to special-case.
struct facts {
  std::string os_name;         // product name, e.g. "Windows Server 2022", "Ubuntu 24.04.1 LTS"
  std::string os_version;      // kernel version, e.g. "10.0.20348", "6.8.0-45-generic"
  std::string os_kernel_build;  // `uname -v`, e.g. "#45-Ubuntu SMP ..."; empty on Windows, where os_version is the build
  std::string os_family;       // "windows", "linux", "darwin", ...
  std::string arch;            // normalized CPU architecture, see normalize_arch()
  std::string virtualization;  // hypervisor vocabulary below; "virtual" unnamed, "none" bare metal
  std::string manufacturer;    // system vendor, e.g. "Dell Inc."
  std::string model;           // system model, e.g. "PowerEdge R650"
  std::string domain;          // DNS domain the host is in; empty when it is in none
  std::string join;            // Windows join state: "domain", "workgroup" or "standalone"; empty unknown
  std::string join_name;       // the AD domain as the join API reports it (usually the DNS name) or the workgroup; empty when none
  std::string smbios_uuid;     // SMBIOS system UUID in smbios_uuid::normalize() form; empty when unknown, a placeholder or a container
  os_release release;          // the distribution, see above
  time_zone zone;              // the time zone; not gathered with the rest but read on every round
  long long cpu_cores;         // logical processors; 0 unknown
  long long memory_gb;         // installed physical memory in whole GB; 0 unknown

  facts() : cpu_cores(0), memory_gb(0) {}
};

// Tag names. Named here rather than spelled at each call site: these are the
// wire format - a fleet selector and a dashboard filter are written against
// them - so renaming one is a breaking change and must be a single edit.
extern const char *const tag_os_name;
extern const char *const tag_os_version;
extern const char *const tag_os_family;
extern const char *const tag_arch;
extern const char *const tag_virtualization;

// The fact sets this producer can be configured to build.
extern const char *const set_os;
extern const char *const set_hardware;

// Normalize a platform's spelling of a CPU architecture to the shared
// vocabulary: `x86_64`, `arm64`, `x86`, `arm`, `ia64`, `riscv64`. Windows
// spells 64-bit Intel `AMD64` and unix `x86_64`; unix spells 64-bit ARM
// `aarch64` and Windows `ARM64`. Unrecognised input is lower-cased and
// returned as it came, so a new architecture publishes something honest
// instead of nothing. Empty input yields an empty string.
//
// Inline: the docker and MySQL producers publish a daemon's or a server's
// architecture in this vocabulary too, and this one function is all of
// host facts they need.
inline std::string normalize_arch(const std::string &raw) {
  std::string value;
  value.reserve(raw.size());
  for (const char c : raw) value.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  if (value.empty()) return "";
  // 64-bit Intel: Windows says AMD64, unix says x86_64, a few tools say x64.
  if (value == "amd64" || value == "x86_64" || value == "x64") return "x86_64";
  // 64-bit ARM: Windows says ARM64, unix says aarch64.
  if (value == "arm64" || value == "aarch64") return "arm64";
  // 32-bit Intel, in every spelling uname and the registry produce.
  if (value == "x86" || value == "i386" || value == "i486" || value == "i586" || value == "i686") return "x86";
  // 32-bit ARM: armv7l, armv6l, arm.
  if (value == "arm" || (value.size() > 3 && value.compare(0, 3, "arm") == 0)) return "arm";
  if (value == "ia64") return "ia64";
  if (value == "riscv64") return "riscv64";
  // Something new. Publish it lower-cased rather than dropping the fact: a
  // wrong-looking value is debuggable, a missing one is not.
  return value;
}

// Map a CPUID hypervisor vendor id (leaf 0x40000000, the 12 bytes of
// EBX:ECX:EDX) to the shared virtualization vocabulary. Returns an empty
// string when the id is not one we know, so the caller can fall back to the
// DMI strings rather than publish a vendor id nobody can select on.
//
// Vocabulary: vmware, hyperv, kvm, xen, virtualbox, qemu, parallels, bhyve,
// acrn, plus two values only a gather can conclude, never this function:
// "virtual" (a hypervisor announced itself but neither CPUID nor SMBIOS names
// it) and "none" (the hypervisor bit was readable and clear). A host where
// even that bit could not be read publishes no virtualization fact at all.
std::string virtualization_from_hypervisor_id(const std::string &id);

// Map the SMBIOS system vendor and product name to the same vocabulary.
// Returns an empty string when neither string is recognised. Matching is
// case-insensitive and on substrings, because vendors pad these fields
// ("VMware, Inc.", "Microsoft Corporation").
//
// This, not CPUID, is what a gather asks first. The hypervisor bit says "a
// hypervisor is running", which on Windows is also true of the machine
// *hosting* it: enabling Hyper-V, WSL2, Windows Sandbox or
// virtualization-based security moves the installed OS into the root
// partition, and it then reads its own hypervisor bit and the "Microsoft Hv"
// vendor id. SMBIOS does not have that problem - a guest gets the
// hypervisor's synthetic strings and a host keeps its OEM's.
std::string virtualization_from_dmi(const std::string &sys_vendor, const std::string &product_name);

// True when the SMBIOS strings name a real machine: both are present and
// neither says hypervisor. That is the signal that outranks the hypervisor
// bit - a box whose firmware calls it a "PowerEdge R650" is the physical
// host, whatever is running on top of it. An empty or placeholder-filled
// SMBIOS answers false, because it says nothing either way.
bool dmi_names_physical_hardware(const std::string &sys_vendor, const std::string &product_name);

// Installed memory in whole GB, rounded to nearest, for a byte count. Rounded
// rather than truncated because firmware reserves a slice of physical memory
// and a 64 GB machine reports something just under 64 GiB - truncation would
// publish `63` and make an exact-match selector useless. Returns 0 for 0
// bytes, and never returns 0 for a non-zero count (a machine with less than
// half a GB still reads as 1).
long long memory_gb_from_bytes(unsigned long long bytes);

// Strip the first label off a host name to leave the DNS domain
// ("web01.corp.example.com" -> "corp.example.com"). Returns an empty string
// for an unqualified name, a trailing-dot-only name, or an empty one.
std::string domain_from_fqdn(const std::string &fqdn);

// Publish the selector tags, and remove the tag of any that could not be
// determined. Shared so that "empty means absent" is decided once: a host
// that loses a fact between two starts (a VM migrated onto hardware the DMI
// does not name) sheds the tag rather than keeping a stale one forever.
//
// Only the five an operator groups hosts by - a tag is matched whole by a
// fleet selector, so this is the wrong channel for the inventory. The rest
// goes into the fact sets below.
//
// Safe to call with a core that predates the tag API; set_tag degrades to a
// no-op there.
void publish_tags(const nscapi::core_wrapper *core, const facts &f);

// A gathered set of values, and when they were read off the machine.
struct snapshot {
  facts values;
  std::time_t taken_at = 0;

  bool valid() const { return taken_at > 0; }
};

// Should this round re-read the machine, or report the snapshot it already
// has? Pure, so the policy is one testable thing rather than a condition
// spelled twice in two modules.
//
// Host facts describe what the machine *is*: the OS it boots, the silicon it
// sits on, how much memory is in it. None of that changes while the process
// runs - changing it means a reboot - so re-reading on the hourly round buys
// nothing and costs whatever the gather costs. Today that is a few registry
// and /sys reads; a `storage` or `software` set is a different matter, and
// the policy has to be right before the expensive producer arrives, not
// after.
//
// So: read on `startup`, and on `manual` because an operator asking for a
// refresh is asking for a real one - that is the escape hatch for the host
// that did gain memory. A `scheduled` or `reload` round reports what is
// held, and says how old it is.
bool should_regather(const std::string &reason, bool have_snapshot);

// Holds the last gathered snapshot for a module.
//
// fetchFacts runs on the core's scheduler and, for a manual refresh, on
// whichever thread served the request, so the two can overlap: hence the
// lock rather than a bare member.
class snapshot_cache {
 public:
  // The values to report this round, re-reading through `gather` when
  // should_regather() says to. `gather` is called without the lock held, so a
  // slow collector does not block a concurrent reader - the cost is that two
  // simultaneous refreshes may both collect, which is the right trade for a
  // call an operator makes by hand.
  snapshot get(const std::string &reason, const std::function<facts()> &gather);

 private:
  boost::mutex mutex_;
  snapshot held_;
};

// Build the fact sets the module is configured to produce into `out`.
//
// `want_os` and `want_hardware` are the module's own settings
// (`[/settings/system/<platform>/facts] os` / `hardware`), so a set that is
// off is simply not written and the core drops it from the document - which
// is what turning a set off means. Shared between the two modules for the
// same reason publish_tags is: a Windows host and a Linux host have to put
// the same value under the same key, or an inventory query has to be written
// twice.
//
// A field the gather could not determine is omitted rather than written
// empty; the builder enforces that too, so there is no guard at each call.
// `taken_at` stamps each set with when its values were read, so a consumer
// shows the age of the numbers rather than the age of the round that carried
// them. Zero leaves the sets unstamped and the core falls back to the round.
void publish_facts(const snapshot &snap, bool want_os, bool want_hardware, nscapi::facts::response &out);

}  // namespace host_facts
