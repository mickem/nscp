// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "suggest_checks.hpp"

#include <gtest/gtest.h>

namespace {
storage_facts::volume volume(const std::string &id, const std::string &type, const std::string &fs = "", const unsigned long long size = 0) {
  storage_facts::volume v;
  v.id = id;
  v.type = type;
  v.filesystem = fs;
  v.size_bytes = size;
  return v;
}
}  // namespace

TEST(suggest_checks, ids_are_plain_names) {
  EXPECT_EQ(suggest_checks::drive_id("C:\\"), "disk_c");
  EXPECT_EQ(suggest_checks::drive_id("/"), "disk_root");
  EXPECT_EQ(suggest_checks::drive_id("/var/log"), "disk_var_log");
  EXPECT_EQ(suggest_checks::drive_id("/mnt/my-data/"), "disk_mnt_my_data");
  EXPECT_EQ(suggest_checks::drive_id("\\\\"), "");
}

TEST(suggest_checks, a_drive_letter_loses_its_backslash) {
  // A trailing backslash would escape the end of an alias line.
  EXPECT_EQ(suggest_checks::drive_argument("C:\\"), "C:");
  EXPECT_EQ(suggest_checks::drive_argument("d:"), "d:");
  EXPECT_EQ(suggest_checks::drive_argument("/home"), "/home");
}

TEST(suggest_checks, a_volume_that_needs_quoting_is_left_out) {
  EXPECT_EQ(suggest_checks::drive_argument("/mnt/my disk"), "");
  EXPECT_EQ(suggest_checks::drive_argument("C:\\mounts\\data\\"), "");
  EXPECT_EQ(suggest_checks::drive_argument(""), "");
}

TEST(suggest_checks, a_fixed_volume_is_recommended_with_its_evidence) {
  const std::vector<suggest_checks::check> all = suggest_checks::for_volumes({volume("C:\\", "fixed", "NTFS", 256ull * 1024 * 1024 * 1024)});
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].id, "disk_c");
  EXPECT_EQ(all[0].command, "check_drivesize");
  EXPECT_EQ(all[0].arguments, "drive=C:");
  EXPECT_EQ(all[0].tier, "recommended");
  EXPECT_EQ(all[0].why, "Fixed volume C: (NTFS, 256 GB): free space.");
}

TEST(suggest_checks, removable_and_remote_volumes_are_optional) {
  const std::vector<suggest_checks::check> all = suggest_checks::for_volumes({volume("/media/usb", "removable"), volume("/mnt/nfs", "remote", "nfs4")});
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].tier, "optional");
  EXPECT_EQ(all[1].tier, "optional");
  EXPECT_NE(all[1].why.find("waits on the server"), std::string::npos);
}

TEST(suggest_checks, optical_ram_and_unknown_volumes_are_not_proposed) {
  EXPECT_TRUE(suggest_checks::for_volumes({volume("D:\\", "cdrom"), volume("R:\\", "ramdisk"), volume("/x", "unknown"), volume("/y", "")}).empty());
}

TEST(suggest_checks, two_volumes_never_share_an_id) {
  const std::vector<suggest_checks::check> all = suggest_checks::for_volumes({volume("/data", "fixed"), volume("/data/", "fixed")});
  EXPECT_EQ(all.size(), 1u);
}
