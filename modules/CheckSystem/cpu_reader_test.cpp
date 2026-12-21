// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "cpu_reader.hpp"

#include <gtest/gtest.h>

// #780: the native reader only sees one processor group, so a host with more
// than one is read through PDH whatever the setting says.
TEST(cpu_reader, one_group_keeps_the_native_reader) {
  const auto c = cpu_reader::choose(1, false, false, false);
  EXPECT_FALSE(c.use_pdh);
  EXPECT_TRUE(c.reason.empty());
  EXPECT_TRUE(c.warning.empty());
}

TEST(cpu_reader, the_setting_picks_pdh_without_a_reason) {
  const auto c = cpu_reader::choose(1, true, false, false);
  EXPECT_TRUE(c.use_pdh);
  EXPECT_TRUE(c.reason.empty());
}

TEST(cpu_reader, more_than_one_group_picks_pdh_and_says_why) {
  const auto c = cpu_reader::choose(2, false, false, false);
  EXPECT_TRUE(c.use_pdh);
  EXPECT_NE(c.reason.find("2 processor groups"), std::string::npos);
  EXPECT_TRUE(c.warning.empty());
}

TEST(cpu_reader, more_than_one_group_with_the_setting_needs_no_reason) {
  const auto c = cpu_reader::choose(2, true, false, false);
  EXPECT_TRUE(c.use_pdh);
  EXPECT_TRUE(c.reason.empty());
}

// disable = pdh stops every PDH counter, so forcing PDH would leave check_cpu
// with nothing; the native reader stays and the gap is logged.
TEST(cpu_reader, pdh_disabled_keeps_the_native_reader_and_warns) {
  const auto c = cpu_reader::choose(2, false, true, false);
  EXPECT_FALSE(c.use_pdh);
  EXPECT_TRUE(c.reason.empty());
  EXPECT_NE(c.warning.find("disable"), std::string::npos);
}

// disable = cpu must keep check_cpu refusing; only the native path checks it.
TEST(cpu_reader, cpu_disabled_is_never_overridden) {
  const auto c = cpu_reader::choose(2, false, false, true);
  EXPECT_FALSE(c.use_pdh);
  EXPECT_TRUE(c.reason.empty());
  EXPECT_TRUE(c.warning.empty());
}

TEST(cpu_reader, one_group_numbers_cpus_as_pdh_does) {
  const auto rows = cpu_reader::rows({"0,0", "0,1", "0,_Total", "_Total"});
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows.at("0,0").name, "core 0");
  EXPECT_EQ(rows.at("0,0").core, 0);
  EXPECT_EQ(rows.at("0,1").name, "core 1");
  EXPECT_EQ(rows.at("0,1").core, 1);
  EXPECT_EQ(rows.at("_Total").name, "total");
  EXPECT_EQ(rows.at("_Total").core, 0);
  EXPECT_EQ(rows.count("0,_Total"), 0u);
}

// The native reader names a CPU "core <n>"; the PDH rows use the same names,
// so filters, perfdata labels and metric keys do not depend on the reader.
TEST(cpu_reader, rows_are_named_as_the_native_reader_names_them) {
  const auto rows = cpu_reader::rows({"0,0", "0,1", "0,2", "_Total"});
  for (const auto &r : rows) {
    if (r.first == "_Total") continue;
    EXPECT_EQ(r.second.name, "core " + std::to_string(r.second.core));
  }
}

// PDH numbers the CPUs of each group from 0: group 1's CPU 0 used to land on
// the same row as group 0's CPU 0.
TEST(cpu_reader, a_second_group_continues_the_numbering) {
  std::set<std::string> tags;
  for (int g = 0; g < 2; ++g) {
    for (int c = 0; c < 48; ++c) tags.insert(std::to_string(g) + "," + std::to_string(c));
    tags.insert(std::to_string(g) + ",_Total");
  }
  tags.insert("_Total");
  const auto rows = cpu_reader::rows(tags);
  EXPECT_EQ(rows.size(), 97u);
  EXPECT_EQ(rows.at("0,47").name, "core 47");
  EXPECT_EQ(rows.at("1,0").name, "core 48");
  EXPECT_EQ(rows.at("1,0").core, 48);
  EXPECT_EQ(rows.at("1,47").name, "core 95");
  EXPECT_EQ(rows.at("1,47").core, 95);
  EXPECT_EQ(rows.at("_Total").name, "total");
  // Every CPU of both groups gets a name of its own.
  std::set<std::string> names;
  for (const auto &r : rows) names.insert(r.second.name);
  EXPECT_EQ(names.size(), 97u);
}

TEST(cpu_reader, groups_of_different_sizes) {
  const auto rows = cpu_reader::rows({"1,1", "0,2", "0,0", "0,1", "1,0"});
  EXPECT_EQ(rows.at("0,2").name, "core 2");
  EXPECT_EQ(rows.at("1,0").name, "core 3");
  EXPECT_EQ(rows.at("1,1").name, "core 4");
  EXPECT_EQ(rows.at("1,1").core, 4);
}

// Kernel and total time are numbered from one set of tags, so a CPU only one
// counter reports cannot shift the other counter's rows.
TEST(cpu_reader, a_cpu_missing_from_one_counter_keeps_the_numbering) {
  // kernel has 0,0 0,1 0,2; total lacks 0,1. The union decides the rows.
  const auto rows = cpu_reader::rows({"0,0", "0,1", "0,2", "1,0"});
  EXPECT_EQ(rows.at("0,2").name, "core 2");
  EXPECT_EQ(rows.at("1,0").name, "core 3");
}

// Instance names come from the system; nothing in them may throw.
TEST(cpu_reader, odd_instance_names_are_skipped_not_thrown) {
  std::map<std::string, cpu_reader::row> rows;
  EXPECT_NO_THROW(rows = cpu_reader::rows({"0,99999999999999999999", "99999999999999999999,0", "x,1", "0,", ",0", "0,1", "core"}));
  EXPECT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows.at("0,1").name, "core 1");
}
