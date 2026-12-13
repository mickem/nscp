// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <facts/smbios_uuid.hpp>
#include <string>

// The guest-to-VM join key. Both sides of a join run through these functions,
// so what is pinned here is that a hypervisor's spelling and a guest's
// spelling of the same VM come out byte-identical, and that nothing which is
// not an identity comes out at all.

namespace {
// A UUID as a hypervisor is told it (`smbios1: uuid=...`, BIOSGUID), and the
// 16 bytes QEMU writes into the type 1 structure for it: the first three
// fields little-endian, the rest as they come (hw/smbios/smbios.c,
// smbios_encode_uuid()).
const char *const configured = "3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d";
const unsigned char stored[16] = {0x10, 0x8c, 0x2b, 0x3f, 0x4e, 0x5d, 0x6a, 0x4b, 0x9c, 0x1d, 0x2e, 0x3f, 0x4a, 0x5b, 0x6c, 0x7d};
// What Linux's product_uuid and dmidecode print for those bytes when the
// table says SMBIOS < 2.6: the first three fields read big-endian.
const char *const printed_pre_26 = "108c2b3f-4e5d-6a4b-9c1d-2e3f4a5b6c7d";

// A minimal SMBIOS table: a type 0 with one string, the type 1 under test, and
// the end marker.
std::string table_with(const unsigned char *uuid, const unsigned char type1_length = 0x1B) {
  std::string t;
  // Type 0 (BIOS), length 0x12, handle 0, one string "BIOS".
  const unsigned char bios[] = {0x00, 0x12, 0x00, 0x00, 0x01, 0x00, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  t.append(reinterpret_cast<const char *>(bios), sizeof(bios));
  t.append("BIOS\0\0", 6);
  std::string sys(type1_length, '\0');
  sys[0] = 0x01;
  sys[1] = static_cast<char>(type1_length);
  sys[2] = 0x01;
  sys[4] = 0x01;  // manufacturer: string 1
  if (type1_length >= 0x18) {
    for (int i = 0; i < 16; ++i) sys[0x08 + i] = static_cast<char>(uuid[i]);
  }
  t += sys;
  t.append("QEMU\0\0", 6);
  const unsigned char end[] = {0x7F, 0x04, 0x02, 0x00, 0x00, 0x00};
  t.append(reinterpret_cast<const char *>(end), sizeof(end));
  return t;
}
}  // namespace

TEST(smbios_uuid, the_stored_bytes_read_as_the_configured_uuid) { EXPECT_EQ(configured, smbios_uuid::from_bytes(stored)); }

TEST(smbios_uuid, every_text_spelling_of_one_uuid_normalises_alike) {
  EXPECT_EQ(configured, smbios_uuid::normalize(configured));
  EXPECT_EQ(configured, smbios_uuid::normalize("3F2B8C10-5D4E-4B6A-9C1D-2E3F4A5B6C7D"));
  // WMI's BIOSGUID and the registry spell a GUID in braces.
  EXPECT_EQ(configured, smbios_uuid::normalize("{3F2B8C10-5D4E-4B6A-9C1D-2E3F4A5B6C7D}"));
  EXPECT_EQ(configured, smbios_uuid::normalize("  3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d\n"));
}

TEST(smbios_uuid, a_pre_2_6_reading_is_the_swapped_spelling_and_swaps_back) {
  // The swapped case: the same bytes, read big-endian. It is a different
  // string, so the reader that produced it must be corrected, not trusted.
  EXPECT_NE(configured, smbios_uuid::normalize(printed_pre_26));
  EXPECT_EQ(configured, smbios_uuid::swap_fields(printed_pre_26));
  EXPECT_EQ(printed_pre_26, smbios_uuid::swap_fields(configured));
  // Swapping is its own inverse.
  EXPECT_EQ(configured, smbios_uuid::swap_fields(smbios_uuid::swap_fields(configured)));
}

TEST(smbios_uuid, what_is_not_a_uuid_is_nothing) {
  EXPECT_EQ("", smbios_uuid::normalize(""));
  EXPECT_EQ("", smbios_uuid::normalize("Not Settable"));
  EXPECT_EQ("", smbios_uuid::normalize("3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7"));    // short
  EXPECT_EQ("", smbios_uuid::normalize("3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7dd"));  // long
  EXPECT_EQ("", smbios_uuid::normalize("3f2b8c105d4e4b6a9c1d2e3f4a5b6c7d"));       // no dashes
  EXPECT_EQ("", smbios_uuid::normalize("3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7g"));   // not hex
  EXPECT_EQ("", smbios_uuid::normalize("{3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d"));  // one brace
  EXPECT_EQ("", smbios_uuid::swap_fields("nonsense"));
}

TEST(smbios_uuid, placeholders_are_never_a_key) {
  // Joining on one of these would join unrelated machines.
  EXPECT_EQ("", smbios_uuid::normalize("00000000-0000-0000-0000-000000000000"));
  EXPECT_EQ("", smbios_uuid::normalize("FFFFFFFF-FFFF-FFFF-FFFF-FFFFFFFFFFFF"));
  EXPECT_EQ("", smbios_uuid::normalize("03000200-0400-0500-0006-000700080009"));
  EXPECT_EQ("", smbios_uuid::normalize("00020003-0004-0005-0006-000700080009"));
  const unsigned char zero[16] = {0};
  EXPECT_EQ("", smbios_uuid::from_bytes(zero));
  unsigned char ff[16];
  for (unsigned char &b : ff) b = 0xFF;
  EXPECT_EQ("", smbios_uuid::from_bytes(ff));
}

TEST(smbios_uuid, the_table_walk_finds_type_1_past_other_structures) { EXPECT_EQ(configured, smbios_uuid::from_table(table_with(stored))); }

TEST(smbios_uuid, a_table_without_a_usable_type_1_has_no_uuid) {
  // SMBIOS 2.0's type 1 ends before the UUID.
  EXPECT_EQ("", smbios_uuid::from_table(table_with(stored, 0x08)));
  // Placeholder bytes.
  const unsigned char zero[16] = {0};
  EXPECT_EQ("", smbios_uuid::from_table(table_with(zero)));
  // No type 1 at all: the end marker comes first.
  const std::string only_end("\x7F\x04\x00\x00\x00\x00", 6);
  EXPECT_EQ("", smbios_uuid::from_table(only_end));
  EXPECT_EQ("", smbios_uuid::from_table(std::string()));
}

TEST(smbios_uuid, a_malformed_table_stops_the_walk_without_reading_past_it) {
  const std::string full = table_with(stored);
  // Cut anywhere before the type 1 UUID has been read in full: nothing.
  const std::size_t type1_at = 0x12 + 6;
  for (std::size_t cut = 0; cut < type1_at + 0x18; ++cut) {
    EXPECT_EQ("", smbios_uuid::from_table(full.substr(0, cut))) << "cut at " << cut;
  }
  // A structure claiming a length past the end of the table.
  std::string lying = full;
  lying[1] = static_cast<char>(0xFF);
  EXPECT_EQ("", smbios_uuid::from_table(lying));
  // A length below the header size.
  std::string tiny = full;
  tiny[1] = 0x02;
  EXPECT_EQ("", smbios_uuid::from_table(tiny));
  // A string set that never ends.
  std::string unterminated = full.substr(0, 0x12);
  unterminated.append("BIOS", 4);
  EXPECT_EQ("", smbios_uuid::from_table(unterminated));
}
