// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cctype>
#include <cstddef>
#include <string>

// The SMBIOS system UUID (SMBIOS type 1, "System Information", offset 08h) in
// the one spelling every producer of it agrees on. It is the guest-to-VM join
// key: a hypervisor writes it into the virtual firmware of each VM and keeps
// it in the VM's configuration, so the in-guest agent's `hardware` set and the
// hypervisor's VM record carry the same string, and a consumer of facts can
// say "the agent on web01 is VM 104 on pve1".
//
// Header-only and platform-neutral, because both sides of the join use it:
// CheckSystem on Windows and on Linux reads the guest's own firmware,
// CheckProxmox and CheckHyperV read the hypervisor's record of it.
//
// ## The canonical form
//
// Lower-case, 8-4-4-4-12 hex digits, no braces:
// `3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d`.
//
// The byte order is the one SMBIOS 2.6 made normative and Windows has always
// used: of the 16 bytes in the table, the first three fields (time_low,
// time_mid, time_hi_and_version) are stored little-endian, the remaining
// eight as they come. Read that way, the bytes spell the UUID a hypervisor
// was told to use:
//
//  - QEMU (and so Proxmox VE) encodes `-smbios type=1,uuid=<u>` into the table
//    in exactly this order (hw/smbios/smbios.c, smbios_encode_uuid()), so the
//    `uuid=` in a VM's `smbios1` setting is the canonical string, lower-cased.
//  - Windows (Win32_ComputerSystemProduct.UUID) reads it this way whatever
//    the SMBIOS version.
//  - Linux (/sys/class/dmi/id/product_uuid) and dmidecode read it this way only
//    when the table says SMBIOS 2.6 or later, and the other way round before
//    that. So the Linux reader does not take product_uuid as printed when it
//    can read the table itself: from_table() applies this order regardless
//    of the version, which is what makes a Linux guest of an old-SMBIOS
//    hypervisor agree with a Windows guest of the same one.
//
// Getting the byte order wrong does not mis-join: the swapped spelling of one
// random UUID is not another VM's UUID. It fails to join, which is why the
// order is fixed here once rather than left to each reader.
namespace smbios_uuid {

namespace detail {
inline int hex_value(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace detail

// UUIDs that are not an identity: the SMBIOS "not present" (all 00) and
// "not settable" (all FF) values, and the placeholder AMI firmware ships in
// boards whose OEM never set one (03000200-0400-0500-0006-000700080009,
// found on many thousands of consumer and white-box machines), in both byte
// orders. Joining on any of them would join unrelated machines, so a
// normalised value is never one of these.
inline bool is_placeholder(const std::string &canonical) {
  if (canonical.find_first_not_of("0-") == std::string::npos) return true;
  if (canonical.find_first_not_of("f-") == std::string::npos) return true;
  return canonical == "03000200-0400-0500-0006-000700080009" || canonical == "00020003-0004-0005-0006-000700080009";
}

// Normalise a UUID as text: trims whitespace, drops one pair of braces
// ({…}, as WMI's BIOSGUID and the registry spell a GUID), lower-cases, and
// checks the 8-4-4-4-12 shape. Returns the canonical string, or "" for
// anything that is not a UUID or is a placeholder (see is_placeholder).
//
// This does not change the byte order: the text is taken to be in the
// canonical order already (see swap_fields() for the case where it is not).
inline std::string normalize(const std::string &text) {
  std::string::size_type begin = text.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos) return "";
  std::string::size_type end = text.find_last_not_of(" \t\r\n");
  std::string value = text.substr(begin, end - begin + 1);
  if (value.size() >= 2 && value.front() == '{' && value.back() == '}') value = value.substr(1, value.size() - 2);
  if (value.size() != 36) return "";
  for (std::size_t i = 0; i < value.size(); ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash) {
      if (value[i] != '-') return "";
    } else {
      if (detail::hex_value(value[i]) < 0) return "";
      value[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(value[i])));
    }
  }
  if (is_placeholder(value)) return "";
  return value;
}

// The same UUID with the byte order of its first three fields reversed: what
// a reader that took the table big-endian (Linux and dmidecode before SMBIOS
// 2.6) printed, turned into the canonical order - or the other way round.
// Expects a canonical string; returns "" for anything else.
inline std::string swap_fields(const std::string &canonical) {
  const std::string u = normalize(canonical);
  if (u.empty()) return "";
  // aabbccdd-eeff-gghh-... -> ddccbbaa-ffee-hhgg-...
  std::string out = u;
  const int map[8] = {6, 7, 4, 5, 2, 3, 0, 1};
  for (int i = 0; i < 8; ++i) out[i] = u[map[i]];
  out[9] = u[11];
  out[10] = u[12];
  out[11] = u[9];
  out[12] = u[10];
  out[14] = u[16];
  out[15] = u[17];
  out[16] = u[14];
  out[17] = u[15];
  return normalize(out);
}

// The 16 bytes of the type 1 UUID field, as stored in the SMBIOS table, in the
// canonical form. "" for the placeholder values.
inline std::string from_bytes(const unsigned char *b) {
  static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
  static const char *const digits = "0123456789abcdef";
  std::string out;
  out.reserve(36);
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
    const unsigned char byte = b[order[i]];
    out += digits[byte >> 4];
    out += digits[byte & 0x0F];
  }
  return normalize(out);
}

// Walk a raw SMBIOS structure table (what Linux exposes as
// /sys/firmware/dmi/tables/DMI, and what GetSystemFirmwareTable('RSMB')
// returns after its 8-byte header on Windows) to the first type 1 structure
// and return its UUID in the canonical form. "" when there is no type 1, its
// formatted area is too short to hold a UUID (SMBIOS 2.0), the UUID is a
// placeholder, or the table is malformed before it is reached. The input is
// untrusted bytes: every length is bounds-checked and the walk is capped.
inline std::string from_table(const unsigned char *data, const std::size_t size) {
  if (data == nullptr) return "";
  std::size_t pos = 0;
  for (int structures = 0; structures < 65535; ++structures) {
    if (size < 4 || pos > size - 4) return "";
    const unsigned char type = data[pos];
    const unsigned char length = data[pos + 1];
    if (length < 4 || length > size - pos) return "";
    if (type == 1) {
      // The UUID is the 16 bytes at 08h; the formatted area has to reach 18h.
      if (length < 0x18) return "";
      return from_bytes(data + pos + 0x08);
    }
    if (type == 127) return "";  // end of table
    // Skip the string set: NUL-terminated strings ending in an extra NUL (just
    // the two NULs when there are none).
    std::size_t k = pos + length;
    while (true) {
      if (k + 1 >= size) return "";
      if (data[k] == 0 && data[k + 1] == 0) break;
      ++k;
    }
    pos = k + 2;
  }
  return "";
}

inline std::string from_table(const std::string &table) { return from_table(reinterpret_cast<const unsigned char *>(table.data()), table.size()); }

}  // namespace smbios_uuid
