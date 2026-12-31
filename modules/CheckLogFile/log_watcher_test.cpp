// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for what the real-time thread waits on, against real files: the
// inotify watcher on Linux and the kqueue one on macOS.

#include "log_watcher.hpp"

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <threads/stop_signal.hpp>
#include <vector>

namespace {

using log_watcher::wait_result;

// Long enough for a loaded build machine; only a failing test waits it out.
constexpr int patience_ms = 10000;

class LogWatcher : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("logwatch-%%%%-%%%%");
    boost::filesystem::create_directories(dir_);
    std::string error;
    ASSERT_TRUE(stop_.create(error)) << error;
  }
  void TearDown() override {
    watcher_.reset();
    boost::system::error_code ec;
    boost::filesystem::remove_all(dir_, ec);
  }

  std::string path(const std::string &name) const { return (dir_ / name).string(); }
  std::string append(const std::string &name, const std::string &text) const {
    std::ofstream(path(name).c_str(), std::ios::binary | std::ios::app) << text;
    return path(name);
  }
  void watch(const std::vector<std::string> &files) { watcher_ = log_watcher::create(files, stop_.wait_fd(), errors_); }
  wait_result wait(const int timeout_ms) {
    what_ = log_watcher::event();
    return watcher_->wait(timeout_ms, what_, error_);
  }
  // Take what is left of a change that can be reported in more than one piece.
  void drain() {
    while (wait(50) == wait_result::changed) {
    }
  }
  // Wait for a file to be reported as replaced, past any other wake-up.
  bool wait_for_replaced(const std::string &file) {
    const auto due = std::chrono::steady_clock::now() + std::chrono::milliseconds(patience_ms);
    while (std::chrono::steady_clock::now() < due) {
      if (wait(patience_ms) == wait_result::changed && what_.replaced.count(file) > 0) return true;
    }
    return false;
  }

  boost::filesystem::path dir_;
  threads::stop_signal stop_;
  std::unique_ptr<log_watcher::watcher> watcher_;
  std::vector<std::string> errors_;
  log_watcher::event what_;
  std::string error_;
};

}  // namespace

TEST_F(LogWatcher, AQuietFileTimesOut) {
  watch({append("a.log", "one\n")});
  EXPECT_TRUE(errors_.empty());
  EXPECT_EQ(wait(50), wait_result::timed_out);
}

TEST_F(LogWatcher, AWriteNamesItsFile) {
  const std::string a = append("a.log", "one\n");
  const std::string b = append("b.log", "one\n");
  watch({a, b});

  append("b.log", "two\n");
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  EXPECT_EQ(what_.file, b);
  EXPECT_TRUE(what_.replaced.empty());
  drain();

  append("a.log", "two\n");
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  EXPECT_EQ(what_.file, a);
}

TEST_F(LogWatcher, TheStopSignalWinsOverAChange) {
  watch({append("a.log", "one\n")});
  append("a.log", "two\n");
  stop_.signal();
  EXPECT_EQ(wait(patience_ms), wait_result::stopped);
}

TEST_F(LogWatcher, WithNothingToWatchItStillStops) {
  watch({});
  EXPECT_EQ(wait(50), wait_result::timed_out);
  stop_.signal();
  EXPECT_EQ(wait(patience_ms), wait_result::stopped);
}

TEST_F(LogWatcher, AFileThatCannotBeWatchedIsReportedAndTheRestIsWatched) {
  const std::string a = append("a.log", "one\n");
  watch({path("missing.log"), a});
  ASSERT_EQ(errors_.size(), 1u);
  EXPECT_NE(errors_[0].find("missing.log"), std::string::npos) << errors_[0];

  append("a.log", "two\n");
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  EXPECT_EQ(what_.file, a);
}

#ifdef __APPLE__
// A new file under the name, as logrotate and newsyslog leave it.
TEST_F(LogWatcher, ARenamedFileIsFollowedByName) {
  const std::string a = append("a.log", "one\n");
  watch({a});

  boost::filesystem::rename(a, path("a.log.1"));
  append("a.log", "two\n");
  EXPECT_TRUE(wait_for_replaced(a));
  drain();

  append("a.log", "three\n");
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  EXPECT_EQ(what_.file, a);
  EXPECT_TRUE(what_.replaced.empty());
}

TEST_F(LogWatcher, ADeletedFileIsFoundWhenItIsBack) {
  const std::string a = append("a.log", "one\n");
  watch({a});

  boost::filesystem::remove(a);
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  EXPECT_TRUE(what_.replaced.empty());
  // Nothing there: the wait is cut short to look again.
  EXPECT_EQ(wait(patience_ms), wait_result::timed_out);

  append("a.log", "two\n");
  EXPECT_TRUE(wait_for_replaced(a));
}

TEST_F(LogWatcher, AFileRenamedAwayAndBackIsTheSameFile) {
  const std::string a = append("a.log", "one\n");
  watch({a});

  boost::filesystem::rename(a, path("a.log.1"));
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  boost::filesystem::rename(path("a.log.1"), a);
  EXPECT_EQ(wait(patience_ms), wait_result::changed);
  EXPECT_EQ(what_.file, a);
  EXPECT_TRUE(what_.replaced.empty());
}
#endif
