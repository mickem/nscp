// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the file positions of a real-time log filter: what counts as
// new data. The plugin singleton is defined in check_logfile_module_test.cpp,
// which this is linked with.

#include "realtime_data.hpp"

#include <gtest/gtest.h>

#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/filesystem.hpp>
#include <fstream>
#include <memory>
#include <string>

namespace {

class RealtimeData : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("logfile-rt-%%%%-%%%%");
    boost::filesystem::create_directories(dir_);
    file_ = dir_ / "a.log";
    append("first\n");
    data_.set_split("", "");
    data_.add_file(file_);
  }
  void TearDown() override {
    boost::system::error_code ec;
    boost::filesystem::remove_all(dir_, ec);
  }

  void append(const std::string &text) const { std::ofstream(file_.string().c_str(), std::ios::binary | std::ios::app) << text; }
  void touch() { data_.touch(boost::posix_time::second_clock::local_time()); }

  static runtime_data::transient_data_type trigger(const std::set<std::string> &replaced = {}) {
    return std::make_shared<runtime_data::transient_data_impl>("", replaced);
  }

  boost::filesystem::path dir_;
  boost::filesystem::path file_;
  runtime_data data_;
};

}  // namespace

TEST_F(RealtimeData, WhatWasThereAtTheStartIsNotNew) {
  touch();
  EXPECT_FALSE(data_.has_changed(trigger()));
}

// touch() follows every alert and every `maximum age` message: a line written
// since the last read must still be new after it.
TEST_F(RealtimeData, TouchDoesNotSkipUnreadLines) {
  append("second\n");
  touch();
  EXPECT_TRUE(data_.has_changed(trigger()));
}

TEST_F(RealtimeData, AFileThatIsGoneIsNewWhenItReturnsWithTheSameSize) {
  boost::filesystem::remove(file_);
  EXPECT_FALSE(data_.has_changed(trigger()));
  touch();
  append("other\n");
  EXPECT_TRUE(data_.has_changed(trigger()));
}

TEST_F(RealtimeData, AReplacedFileIsNewWhateverItsSize) {
  EXPECT_FALSE(data_.has_changed(trigger()));
  EXPECT_FALSE(data_.has_changed(trigger({"/some/other.log"})));
  EXPECT_TRUE(data_.has_changed(trigger({file_.string()})));
}
