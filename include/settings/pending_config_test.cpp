// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <settings/pending_config.hpp>
#include <settings/test_helpers.hpp>

using settings_test::read_file;
using settings_test::temp_dir;

namespace pending = settings::pending;

TEST(pending_config, a_missing_file_is_writable_when_its_folder_is) {
  temp_dir dir;
  EXPECT_TRUE(pending::probe_writable(dir.file("nope.ini").string()).writable);
}

#ifndef WIN32
// Written under another name and renamed, so a reader never sees half of it.
TEST(pending_config, a_private_file_is_replaced_whole_and_leaves_nothing_behind) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pending-%%%%%%%%");
  boost::filesystem::create_directories(dir);
  const std::string file = (dir / "staged.ini").string();
  ASSERT_EQ("", settings::pending::write_private_file(file, "first"));
  ASSERT_EQ("", settings::pending::write_private_file(file, "second"));

  EXPECT_EQ("second", read_file(file));
  EXPECT_FALSE(boost::filesystem::exists(file + ".partial"));
  struct stat info {};
  ASSERT_EQ(0, ::stat(file.c_str(), &info));
  EXPECT_EQ(static_cast<mode_t>(0600), info.st_mode & 07777);
  boost::filesystem::remove_all(dir);
}
#endif
