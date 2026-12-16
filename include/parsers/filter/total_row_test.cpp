// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>
#include <parsers/filter/total_row.hpp>

namespace tr = modern_filter::total_row;
typedef std::vector<std::string> list;

TEST(TotalRow, ParsesTheModes) {
  tr::mode m = tr::only;
  for (const char *text : {"", "false", "FALSE", "0", "no", "off"}) {
    m = tr::only;
    EXPECT_TRUE(tr::parse_mode(text, m)) << text;
    EXPECT_EQ(m, tr::off) << text;
  }
  for (const char *text : {"true", "True", "1", "yes", "on"}) {
    EXPECT_TRUE(tr::parse_mode(text, m)) << text;
    EXPECT_EQ(m, tr::with_records) << text;
  }
  for (const char *text : {"only", "ONLY"}) {
    EXPECT_TRUE(tr::parse_mode(text, m)) << text;
    EXPECT_EQ(m, tr::only) << text;
  }
  for (const char *text : {"sometimes", "tru", "only ", "2"}) EXPECT_FALSE(tr::parse_mode(text, m)) << text;
}

TEST(TotalRow, TheWrittenFilterDropsNoneAndEmpty) {
  EXPECT_EQ(tr::written_filters(list{"none"}), list{});
  EXPECT_EQ(tr::written_filters(list{"", "name != 'lo'", "none"}), list{"name != 'lo'"});
  EXPECT_EQ(tr::written_filters(list{}), list{});
}

TEST(TotalRow, OffLeavesTheFilterAlone) {
  EXPECT_EQ(tr::engine_filters(tr::off, list{"name != 'lo'"}, "is_total = 1"), list{"name != 'lo'"});
  EXPECT_EQ(tr::engine_filters(tr::off, list{}, "is_total = 1"), list{});
}

// The records keep being filtered as written; the total is let through.
TEST(TotalRow, WithRecordsWidensEachFilter) {
  EXPECT_EQ(tr::engine_filters(tr::with_records, list{"name != 'lo'"}, "is_total = 1"), list{"(name != 'lo') or is_total = 1"});
  // The parentheses keep an "or" inside the filter from binding to the marker.
  EXPECT_EQ(tr::engine_filters(tr::with_records, list{"a = 1 or b = 2", "c = 3"}, "is_total = 1"),
            (list{"(a = 1 or b = 2) or is_total = 1", "(c = 3) or is_total = 1"}));
  // No filter: everything passes already, the total included.
  EXPECT_EQ(tr::engine_filters(tr::with_records, list{}, "is_total = 1"), list{});
}

// Only the total is reported, whatever the filter says about the records.
TEST(TotalRow, OnlyReportsTheMarkedRecord) {
  EXPECT_EQ(tr::engine_filters(tr::only, list{"name != 'lo'"}, "is_total = 1"), list{"is_total = 1"});
  EXPECT_EQ(tr::engine_filters(tr::only, list{}, "is_total = 1"), list{"is_total = 1"});
}
