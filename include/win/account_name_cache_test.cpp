// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <string>
#include <vector>
#include <win/account_name_cache.hpp>

using win_list_processes::account_name_cache;

namespace {
const std::chrono::minutes ttl(5);
const std::chrono::seconds patience(30);

// A cache on a clock the test moves, and a lookup that counts its calls.
struct fixture {
  account_name_cache::clock::time_point now;
  int lookups = 0;
  account_name_cache cache;

  fixture() : cache(ttl, [this]() { return now; }) {}

  std::string found(const std::string &sid, const std::string &name) {
    return cache.resolve(sid, now, [this, &name](std::string &out) {
      ++lookups;
      out = name;
      return true;
    });
  }
  std::string failed(const std::string &sid) {
    return cache.resolve(sid, now, [this](std::string &) {
      ++lookups;
      return false;
    });
  }
};
}  // namespace

TEST(account_name_cache, a_name_is_looked_up_once_and_kept) {
  fixture f;
  EXPECT_EQ(f.found("S-1", "DOM\\a"), "DOM\\a");
  f.now += std::chrono::hours(24 * 365);
  EXPECT_EQ(f.found("S-1", "DOM\\other"), "DOM\\a");
  EXPECT_EQ(f.lookups, 1);
}

TEST(account_name_cache, each_sid_has_its_own_name) {
  fixture f;
  EXPECT_EQ(f.found("S-1", "DOM\\a"), "DOM\\a");
  EXPECT_EQ(f.found("S-2", "DOM\\b"), "DOM\\b");
  EXPECT_EQ(f.failed("S-3"), "");
  EXPECT_EQ(f.found("S-1", "x"), "DOM\\a");
  EXPECT_EQ(f.found("S-2", "x"), "DOM\\b");
  EXPECT_EQ(f.lookups, 3);
}

TEST(account_name_cache, a_failure_is_not_retried_for_every_process_of_a_scan) {
  fixture f;
  for (int i = 0; i < 100; ++i) EXPECT_EQ(f.failed("S-1"), "");
  EXPECT_EQ(f.lookups, 1);
}

TEST(account_name_cache, a_failure_is_retried_once_it_has_expired) {
  fixture f;
  EXPECT_EQ(f.failed("S-1"), "");
  f.now += ttl - std::chrono::seconds(1);
  EXPECT_EQ(f.found("S-1", "DOM\\a"), "");
  f.now += std::chrono::seconds(1);
  EXPECT_EQ(f.found("S-1", "DOM\\a"), "DOM\\a");
  EXPECT_EQ(f.lookups, 2);
}

TEST(account_name_cache, a_second_failure_is_remembered_as_long_as_the_first) {
  fixture f;
  f.failed("S-1");
  f.now += ttl;
  f.failed("S-1");
  f.now += ttl - std::chrono::seconds(1);
  f.failed("S-1");
  EXPECT_EQ(f.lookups, 2);
}

// A lookup that times out slowly must not have used up its own time to live.
TEST(account_name_cache, a_failure_expires_counted_from_the_end_of_the_lookup) {
  fixture f;
  f.cache.resolve("S-1", f.now, [&f](std::string &) {
    f.now += ttl * 2;
    return false;
  });
  EXPECT_EQ(f.failed("S-1"), "");
  EXPECT_EQ(f.lookups, 0);
}

// Many slow failures can make one scan outlast the time to live.
TEST(account_name_cache, a_scan_does_not_repeat_its_own_failures_however_long_it_takes) {
  fixture f;
  const account_name_cache::clock::time_point scan_started = f.now;
  const auto lookup = [&f](std::string &) {
    ++f.lookups;
    f.now += ttl * 2;
    return false;
  };
  for (int process = 0; process < 3; ++process) {
    f.cache.resolve("S-1", scan_started, lookup);
    f.cache.resolve("S-2", scan_started, lookup);
  }
  EXPECT_EQ(f.lookups, 2);
  // The next scan starts after S-1 expired.
  EXPECT_EQ(f.found("S-1", "DOM\\a"), "DOM\\a");
}

TEST(account_name_cache, what_a_failed_lookup_wrote_is_not_a_name) {
  fixture f;
  const auto lookup = [](std::string &out) {
    out = "junk";
    return false;
  };
  EXPECT_EQ(f.cache.resolve("S-1", f.now, lookup), "");
  EXPECT_EQ(f.failed("S-1"), "");
}

TEST(account_name_cache, a_lookup_that_throws_is_not_remembered) {
  fixture f;
  EXPECT_THROW(f.cache.resolve("S-1", f.now, [](std::string &) -> bool { throw std::runtime_error("boom"); }), std::runtime_error);
  EXPECT_EQ(f.found("S-1", "DOM\\a"), "DOM\\a");
}

TEST(account_name_cache, a_known_name_is_served_while_another_is_looked_up) {
  account_name_cache cache(ttl);
  cache.resolve("S-1", account_name_cache::clock::now(), [](std::string &out) {
    out = "DOM\\a";
    return true;
  });

  std::promise<void> started, release;
  std::shared_future<void> released = release.get_future().share();
  std::future<std::string> slow = std::async(std::launch::async, [&]() {
    return cache.resolve("S-2", account_name_cache::clock::now(), [&](std::string &out) {
      started.set_value();
      released.wait();
      out = "DOM\\b";
      return true;
    });
  });
  started.get_future().wait();
  std::future<std::string> known =
      std::async(std::launch::async, [&]() { return cache.resolve("S-1", account_name_cache::clock::now(), [](std::string &) { return false; }); });
  const std::future_status status = known.wait_for(patience);
  release.set_value();
  EXPECT_EQ(status, std::future_status::ready);
  EXPECT_EQ(known.get(), "DOM\\a");
  EXPECT_EQ(slow.get(), "DOM\\b");
}

TEST(account_name_cache, threads_asking_for_the_same_sid_share_one_lookup) {
  for (const bool found : {true, false}) {
    account_name_cache cache(ttl);
    std::atomic<int> lookups(0);
    std::promise<void> started, release;
    std::shared_future<void> released = release.get_future().share();
    const auto lookup = [&](std::string &out) {
      if (++lookups == 1) started.set_value();
      released.wait();
      out = "DOM\\a";
      return found;
    };
    std::vector<std::future<std::string>> threads;
    threads.push_back(std::async(std::launch::async, [&]() { return cache.resolve("S-1", account_name_cache::clock::now(), lookup); }));
    started.get_future().wait();
    for (int i = 0; i < 9; ++i)
      threads.push_back(std::async(std::launch::async, [&]() { return cache.resolve("S-1", account_name_cache::clock::now(), lookup); }));
    // None of them may answer before the lookup has. Without the sharing they
    // would be in lookups of their own by now.
    EXPECT_EQ(threads.back().wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
    release.set_value();
    for (std::future<std::string> &t : threads) EXPECT_EQ(t.get(), found ? "DOM\\a" : "");
    EXPECT_EQ(lookups, 1);
  }
}

TEST(account_name_cache, a_waiter_takes_over_from_a_lookup_that_threw) {
  account_name_cache cache(ttl);
  std::promise<void> started, release;
  std::shared_future<void> released = release.get_future().share();
  std::future<std::string> first = std::async(std::launch::async, [&]() {
    return cache.resolve("S-1", account_name_cache::clock::now(), [&](std::string &) -> bool {
      started.set_value();
      released.wait();
      throw std::runtime_error("boom");
    });
  });
  started.get_future().wait();
  std::future<std::string> second = std::async(std::launch::async, [&]() {
    return cache.resolve("S-1", account_name_cache::clock::now(), [](std::string &out) {
      out = "DOM\\a";
      return true;
    });
  });
  EXPECT_EQ(second.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
  release.set_value();
  EXPECT_THROW(first.get(), std::runtime_error);
  EXPECT_EQ(second.get(), "DOM\\a");
}

TEST(account_name_cache, the_retry_of_a_failure_holds_nobody_else_up) {
  account_name_cache cache(ttl);
  const account_name_cache::clock::time_point start = account_name_cache::clock::now();
  const account_name_cache::clock::time_point later = start + ttl * 2;
  cache.resolve("S-1", start, [](std::string &) { return false; });

  std::promise<void> started, release;
  std::shared_future<void> released = release.get_future().share();
  std::future<std::string> retry = std::async(std::launch::async, [&]() {
    return cache.resolve("S-1", later, [&](std::string &out) {
      started.set_value();
      released.wait();
      out = "DOM\\a";
      return true;
    });
  });
  started.get_future().wait();
  std::atomic<int> lookups(0);
  const auto counted = [&](std::string &) {
    ++lookups;
    return false;
  };
  std::future<std::string> other = std::async(std::launch::async, [&]() { return cache.resolve("S-1", later, counted); });
  const std::future_status status = other.wait_for(patience);
  release.set_value();
  EXPECT_EQ(status, std::future_status::ready);
  EXPECT_EQ(other.get(), "");
  EXPECT_EQ(retry.get(), "DOM\\a");
  EXPECT_EQ(cache.resolve("S-1", later, counted), "DOM\\a");
  EXPECT_EQ(lookups, 0);
}
