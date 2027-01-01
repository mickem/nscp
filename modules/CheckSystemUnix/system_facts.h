// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#ifndef NSCP_SYSTEM_FACTS_H
#define NSCP_SYSTEM_FACTS_H

#include <boost/optional.hpp>
#include <facts/host_facts.hpp>
#include <string>

#include "check_os_version.h"

namespace system_facts {

// Build the facts row from already-read inputs. Pure, exposed for unit tests:
// every value that needs deciding is decided here, and gather() below only
// reads the files and calls uname.
//
// `os_release` is the raw contents of /etc/os-release, `sys_vendor` and
// `product_name` the SMBIOS strings from /sys/class/dmi/id (empty where the
// kernel exposes none, as on a container or a non-DMI board), `cpuinfo_flags`
// the `flags` line of /proc/cpuinfo, and the rest comes from uname(2) and the
// sysconf counters.
host_facts::facts build(const std::string &os_release, const std::string &uname_sysname, const std::string &uname_release, const std::string &uname_machine,
                        const std::string &hostname, const std::string &sys_vendor, const std::string &product_name, const std::string &cpuinfo_flags,
                        long cpu_cores, unsigned long long memory_bytes);

// The same, from inputs a platform has already interpreted: the distribution
// identity (os_version::read_os_release()), the vendor and model, and whether
// the CPU says it runs under a hypervisor - true or false when the platform
// can tell, none when it cannot (an unreadable /proc/cpuinfo). The string
// overload above parses /etc/os-release and the cpuinfo flags into these.
struct inputs {
  os_version::os_release_info release;
  std::string uname_sysname;
  std::string uname_release;
  std::string uname_version;
  std::string uname_machine;
  std::string hostname;
  std::string vendor;
  std::string model;
  boost::optional<bool> hypervisor;
  long cpu_cores = 0;
  unsigned long long memory_bytes = 0;
};
host_facts::facts build(const inputs &in);

// The `hardware` set's smbios_uuid (the guest-to-VM join key, see
// facts/smbios_uuid.hpp) from what Linux exposes, every one of them readable
// by root only:
//
//  - `table`: /sys/firmware/dmi/tables/DMI, the raw SMBIOS structure table.
//    Preferred, because it is read in the canonical byte order whatever the
//    SMBIOS version - the same order Windows and the hypervisors use.
//  - `product_uuid`: /sys/class/dmi/id/product_uuid, the kernel's rendering.
//    The kernel prints the first three fields in the canonical order only
//    when the table says SMBIOS 2.6 or later, so it is used only when the
//    table cannot be read (a kernel older than 4.2 has no tables directory),
//    and turned round when `entry_point`
//    (/sys/firmware/dmi/tables/smbios_entry_point) says the version is older.
//
// `in_container` wins over both: a container sees its host's DMI (sysfs is
// not namespaced), and reporting the host's UUID from every container on it
// would join all of them to the host. Empty when there is no usable value.
std::string machine_uuid(bool in_container, const std::string &table, const std::string &product_uuid, const std::string &entry_point);

// The time zone in force at one point in time, as localtime(3) has it.
struct zone_sample {
  std::string name;  // "CET"
  long offset_seconds = 0;
};

// The zone from what is in force in January and in July. Pure. Not from
// tm_isdst, which some zone databases set in Ireland's winter. A zone whose
// standard offset changes between the two reads as one with daylight time for
// that year.
host_facts::time_zone make_timezone(const std::string &name, const zone_sample &january, const zone_sample &july);

// The zone's database name ("Europe/Stockholm") from the TZ variable, which
// wins when it is set, what the /etc/localtime link points at, and the
// contents of /etc/timezone. Pure. Empty when none of them names it.
std::string zone_name(const std::string &tz, const std::string &localtime_link, const std::string &etc_timezone);

// This host's time zone; timezone_facts_unix.cpp. Not part of gather(), whose
// values are cached: the zone can change while the agent runs, so it is read on
// every round.
host_facts::time_zone read_timezone();

// Gather this host's facts. Every source is a local file, uname(2), sysctl or
// sysconf(3) - nothing forks, and nothing calls the resolver, because this
// runs on the module load path where a host with an unreachable nameserver
// would otherwise hold up the whole service start. That is why `domain` is
// derived from the configured host name and stays empty when that name is
// unqualified, rather than being resolved the way check_hostname does on
// demand. Defined per platform: hardware_source_linux.cpp reads
// /etc/os-release, DMI and /proc/cpuinfo; hardware_source_darwin.cpp sysctl.
host_facts::facts gather();

}  // namespace system_facts

#endif  // NSCP_SYSTEM_FACTS_H
