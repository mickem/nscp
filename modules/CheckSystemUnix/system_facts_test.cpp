// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "system_facts.h"

#include <gtest/gtest.h>
#include <time.h>

#include <cstdlib>

// The unix half of host facts: build() turns already-read file contents,
// uname fields and sysconf counters into the facts row, so every decision is
// testable without a machine that happens to be a VM, an ARM board or a
// container.

namespace {
const char *const ubuntu_os_release =
    "PRETTY_NAME=\"Ubuntu 24.04.1 LTS\"\n"
    "NAME=\"Ubuntu\"\n"
    "VERSION_ID=\"24.04\"\n"
    "VERSION=\"24.04.1 LTS (Noble Numbat)\"\n"
    "ID=ubuntu\n"
    "ID_LIKE=debian\n";

const char *const bare_metal_flags = "fpu vme de pse tsc msr pae mce cx8 apic sep";
const char *const virtualized_flags = "fpu vme de pse tsc msr pae mce cx8 apic sep hypervisor lahf_lm";

host_facts::facts build_default(const std::string &sys_vendor = "Dell Inc.", const std::string &product = "PowerEdge R650",
                                const std::string &flags = bare_metal_flags) {
  return system_facts::build(ubuntu_os_release, "Linux", "6.8.0-45-generic", "x86_64", "web01.corp.example.com", sys_vendor, product, flags, 16,
                             64ULL * 1024 * 1024 * 1024);
}
}  // namespace

TEST(system_facts_unix, the_distribution_is_the_product_name) { EXPECT_EQ("Ubuntu 24.04.1 LTS", build_default().os_name); }

TEST(system_facts_unix, the_kernel_release_is_the_os_version) {
  // Windows publishes its build number here, so a "still on the old kernel"
  // selector reads the same on both platforms.
  EXPECT_EQ("6.8.0-45-generic", build_default().os_version);
}

TEST(system_facts_unix, the_family_is_the_lowercased_kernel_name) {
  EXPECT_EQ("linux", build_default().os_family);
  const host_facts::facts freebsd = system_facts::build(ubuntu_os_release, "FreeBSD", "14.1-RELEASE", "amd64", "host", "", "", "", 4, 1024ULL * 1024 * 1024);
  EXPECT_EQ("freebsd", freebsd.os_family);
}

TEST(system_facts_unix, the_architecture_is_normalized) {
  EXPECT_EQ("x86_64", build_default().arch);
  const host_facts::facts arm =
      system_facts::build(ubuntu_os_release, "Linux", "6.8.0-45", "aarch64", "pi", "", "Raspberry Pi 5", "", 4, 8ULL * 1024 * 1024 * 1024);
  EXPECT_EQ("arm64", arm.arch);
}

TEST(system_facts_unix, size_comes_from_the_counters) {
  const host_facts::facts f = build_default();
  EXPECT_EQ(16, f.cpu_cores);
  EXPECT_EQ(64, f.memory_gb);
}

TEST(system_facts_unix, the_domain_comes_from_a_qualified_hostname) { EXPECT_EQ("corp.example.com", build_default().domain); }

TEST(system_facts_unix, an_unqualified_hostname_publishes_no_domain) {
  const host_facts::facts f =
      system_facts::build(ubuntu_os_release, "Linux", "6.8.0-45", "x86_64", "web01", "", "", bare_metal_flags, 2, 1024ULL * 1024 * 1024);
  EXPECT_EQ("", f.domain);
}

TEST(system_facts_unix, dmi_names_the_hardware) {
  const host_facts::facts f = build_default();
  EXPECT_EQ("Dell Inc.", f.manufacturer);
  EXPECT_EQ("PowerEdge R650", f.model);
  EXPECT_EQ("none", f.virtualization);
}

TEST(system_facts_unix, firmware_placeholders_are_not_facts) {
  // A whitebox board fills these in with the SMBIOS default strings; they
  // look like an answer and are not one.
  const host_facts::facts f = build_default("To Be Filled By O.E.M.", "Default string");
  EXPECT_EQ("", f.manufacturer);
  EXPECT_EQ("", f.model);
}

TEST(system_facts_unix, dmi_strings_are_trimmed) {
  // The /sys/class/dmi/id files end in a newline.
  const host_facts::facts f = build_default("Dell Inc.\n", "PowerEdge R650\n");
  EXPECT_EQ("Dell Inc.", f.manufacturer);
  EXPECT_EQ("PowerEdge R650", f.model);
}

TEST(system_facts_unix, a_named_hypervisor_is_named) {
  EXPECT_EQ("vmware", build_default("VMware, Inc.", "VMware Virtual Platform", virtualized_flags).virtualization);
  EXPECT_EQ("kvm", build_default("QEMU", "KVM Virtual Machine", virtualized_flags).virtualization);
  EXPECT_EQ("kvm", build_default("Amazon EC2", "m5.large", virtualized_flags).virtualization);
}

TEST(system_facts_unix, an_unnamed_hypervisor_is_still_not_bare_metal) {
  // The cpuinfo flag says virtualized and the DMI strings say nothing. "none"
  // here would make every "is this bare metal" selector match a VM.
  EXPECT_EQ("virtual", build_default("", "", virtualized_flags).virtualization);
}

TEST(system_facts_unix, named_hardware_outranks_the_hypervisor_flag) {
  // A KVM host reads its own OEM strings; on Windows the same rule keeps a
  // desktop with VBS enabled from calling itself a VM. Both platforms decide
  // this the same way, so the two must agree here.
  EXPECT_EQ("none", build_default("Dell Inc.", "PowerEdge R650", virtualized_flags).virtualization);
}

TEST(system_facts_unix, an_unreadable_cpuinfo_leaves_virtualization_unknown) {
  // No flags line and no DMI strings: nothing is known, so nothing is
  // published - rather than guessing bare metal.
  EXPECT_EQ("", build_default("", "", "").virtualization);
}

TEST(system_facts_unix, dmi_still_decides_when_cpuinfo_is_unreadable) {
  EXPECT_EQ("vmware", build_default("VMware, Inc.", "VMware Virtual Platform", "").virtualization);
}

TEST(system_facts_unix, a_host_without_os_release_falls_back_to_the_kernel_name) {
  const host_facts::facts f = system_facts::build("", "Linux", "6.8.0-45", "x86_64", "box", "", "", bare_metal_flags, 1, 1024ULL * 1024 * 1024);
  EXPECT_EQ("Linux", f.os_name);
  EXPECT_EQ("linux", f.os_family);
  EXPECT_EQ("6.8.0-45", f.os_version);
}

TEST(system_facts_unix, os_release_without_a_pretty_name_composes_one) {
  const char *const terse = "NAME=\"Alpine Linux\"\nVERSION_ID=3.20.3\nID=alpine\n";
  const host_facts::facts f = system_facts::build(terse, "Linux", "6.6.0", "x86_64", "box", "", "", bare_metal_flags, 1, 1024ULL * 1024 * 1024);
  EXPECT_EQ("Alpine Linux 3.20.3", f.os_name);
}

TEST(system_facts_unix, unknown_counters_publish_nothing) {
  const host_facts::facts f = system_facts::build(ubuntu_os_release, "Linux", "6.8.0-45", "x86_64", "box", "", "", bare_metal_flags, 0, 0);
  EXPECT_EQ(0, f.cpu_cores);
  EXPECT_EQ(0, f.memory_gb);
}

// --- the guest-to-VM join key ---------------------------------------------------

namespace {
// The UUID a hypervisor was configured with, the bytes QEMU stores for it, and
// what the kernel prints for those bytes on either side of SMBIOS 2.6.
const char *const vm_uuid = "3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d";
const char *const printed_26 = "3F2B8C10-5D4E-4B6A-9C1D-2E3F4A5B6C7D\n";
const char *const printed_pre_26 = "108c2b3f-4e5d-6a4b-9c1d-2e3f4a5b6c7d\n";

std::string type1_table() {
  const unsigned char stored[16] = {0x10, 0x8c, 0x2b, 0x3f, 0x4e, 0x5d, 0x6a, 0x4b, 0x9c, 0x1d, 0x2e, 0x3f, 0x4a, 0x5b, 0x6c, 0x7d};
  std::string sys(0x1B, '\0');
  sys[0] = 0x01;
  sys[1] = 0x1B;
  for (int i = 0; i < 16; ++i) sys[0x08 + i] = static_cast<char>(stored[i]);
  sys.append("\0\0", 2);
  sys.append("\x7F\x04\x00\x00\x00\x00", 6);
  return sys;
}

std::string entry_point(const unsigned char major, const unsigned char minor) {
  std::string e(0x1F, '\0');
  e.replace(0, 4, "_SM_");
  e[0x05] = 0x1F;
  e[0x06] = static_cast<char>(major);
  e[0x07] = static_cast<char>(minor);
  e.replace(0x10, 5, "_DMI_");
  return e;
}
}  // namespace

TEST(system_facts_unix, the_smbios_table_gives_the_configured_uuid_whatever_the_version) {
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, type1_table(), "", ""));
  // The table is read in one order regardless of what the entry point says,
  // and wins over what the kernel printed.
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, type1_table(), printed_pre_26, entry_point(2, 4)));
}

TEST(system_facts_unix, product_uuid_is_the_fallback_and_is_turned_round_before_smbios_2_6) {
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, "", printed_26, entry_point(2, 8)));
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, "", printed_26, entry_point(2, 6)));
  // The swapped case: before 2.6 the kernel printed the first three fields
  // big-endian.
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, "", printed_pre_26, entry_point(2, 5)));
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, "", printed_pre_26, entry_point(2, 3)));
  // No readable entry point: taken as printed. A wrong order there misses a
  // join; it cannot make one with another VM.
  EXPECT_EQ(vm_uuid, system_facts::machine_uuid(false, "", printed_26, ""));
}

TEST(system_facts_unix, a_container_never_reports_its_hosts_uuid) {
  // sysfs is not namespaced: a container reads the host's DMI, and every
  // container on the host would claim to be the host.
  EXPECT_EQ("", system_facts::machine_uuid(true, type1_table(), printed_26, entry_point(2, 8)));
}

TEST(system_facts_unix, an_unprivileged_or_dmi_less_host_has_no_uuid) {
  // Every source is root only; a microVM has none of them.
  EXPECT_EQ("", system_facts::machine_uuid(false, "", "", ""));
  // A table that yields nothing is not second-guessed by product_uuid.
  EXPECT_EQ("", system_facts::machine_uuid(false, std::string("\x7F\x04\x00\x00\x00\x00", 6), printed_26, ""));
  // Placeholders are no identity.
  EXPECT_EQ("", system_facts::machine_uuid(false, "", "03000200-0400-0500-0006-000700080009", ""));
  EXPECT_EQ("", system_facts::machine_uuid(false, "", "00000000-0000-0000-0000-000000000000", ""));
}

TEST(system_facts_unix, the_os_release_fields_are_kept_apart) {
  const host_facts::facts f = build_default();
  EXPECT_EQ("Ubuntu", f.release.name);
  EXPECT_EQ("ubuntu", f.release.id);
  EXPECT_EQ("debian", f.release.id_like);
  EXPECT_EQ("24.04.1 LTS (Noble Numbat)", f.release.version);
  EXPECT_EQ("24.04", f.release.version_id);
  EXPECT_EQ("Ubuntu 24.04.1 LTS", f.release.pretty_name);
  EXPECT_EQ("", f.release.version_codename);
}

TEST(system_facts_zone, the_name_comes_from_tz_then_the_link_then_the_debian_file) {
  using system_facts::zone_name;
  EXPECT_EQ("Europe/Stockholm", zone_name("", "/usr/share/zoneinfo/Europe/Stockholm", "Etc/UTC"));
  EXPECT_EQ("Etc/UTC", zone_name("", "../usr/share/zoneinfo/Etc/UTC", ""));
  // Where macOS keeps it.
  EXPECT_EQ("America/New_York", zone_name("", "/var/db/timezone/zoneinfo/America/New_York", ""));
  EXPECT_EQ("Asia/Tokyo", zone_name("", "", "Asia/Tokyo"));
  EXPECT_EQ("Asia/Tokyo", zone_name(":Asia/Tokyo", "/usr/share/zoneinfo/Etc/UTC", "Etc/UTC"));
  EXPECT_EQ("Asia/Tokyo", zone_name("/usr/share/zoneinfo/Asia/Tokyo", "", ""));
  EXPECT_EQ("", zone_name("", "/etc/my-zone", ""));
  // TZ can name the host's own zone by its file.
  EXPECT_EQ("Europe/Stockholm", zone_name(":/etc/localtime", "/usr/share/zoneinfo/Europe/Stockholm", ""));
  EXPECT_EQ("Asia/Tokyo", zone_name("/etc/localtime", "", "Asia/Tokyo"));
  // Any other file is not the host's zone.
  EXPECT_EQ("", zone_name("/opt/my-zone", "/usr/share/zoneinfo/Europe/Stockholm", "Europe/Stockholm"));
}

TEST(system_facts_zone, standard_time_is_the_half_year_closer_to_utc_on_both_hemispheres) {
  system_facts::zone_sample cet, cest;
  cet.name = "CET";
  cet.offset_seconds = 3600;
  cest.name = "CEST";
  cest.offset_seconds = 7200;
  for (const host_facts::time_zone &z : {system_facts::make_timezone("z", cet, cest), system_facts::make_timezone("z", cest, cet)}) {
    EXPECT_EQ("CET", z.standard);
    EXPECT_EQ("CEST", z.daylight);
    EXPECT_TRUE(z.has_utc_offset);
    EXPECT_EQ(60, z.utc_offset_minutes);
  }
}

// POSIX rules, which need no zone database.
TEST(system_facts_zone, the_zone_of_the_process_is_read) {
  const char *const before = std::getenv("TZ");
  const std::string saved = before == nullptr ? "" : before;
  ::setenv("TZ", "NST3:30NDT,M3.2.0,M11.1.0", 1);
  const host_facts::time_zone north = system_facts::read_timezone();
  ::setenv("TZ", "AEST-10AEDT,M10.1.0,M4.1.0/3", 1);
  const host_facts::time_zone south = system_facts::read_timezone();
  ::setenv("TZ", "", 1);
  const host_facts::time_zone utc = system_facts::read_timezone();
  if (before == nullptr) {
    ::unsetenv("TZ");
  } else {
    ::setenv("TZ", saved.c_str(), 1);
  }
  ::tzset();
  EXPECT_EQ("NST", north.standard);
  EXPECT_EQ("NDT", north.daylight);
  EXPECT_EQ(-210, north.utc_offset_minutes);
  EXPECT_EQ("AEST", south.standard);
  EXPECT_EQ("AEDT", south.daylight);
  EXPECT_EQ(600, south.utc_offset_minutes);
  EXPECT_EQ("UTC", utc.name);
  EXPECT_EQ("UTC", utc.standard);
  EXPECT_EQ("UTC", utc.daylight);
  EXPECT_EQ(0, utc.utc_offset_minutes);
}
