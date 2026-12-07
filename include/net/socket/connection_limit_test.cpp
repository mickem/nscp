// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <net/socket/connection_limit.hpp>
#include <vector>

using socket_helpers::server::connection_limit;

TEST(connection_limit, admits_up_to_the_limit_and_no_further) {
  connection_limit limit(2);
  connection_limit::ticket a = limit.try_acquire();
  connection_limit::ticket b = limit.try_acquire();
  connection_limit::ticket c = limit.try_acquire();

  EXPECT_TRUE(a);
  EXPECT_TRUE(b);
  EXPECT_FALSE(c) << "a third connection over a limit of two";
  EXPECT_EQ(limit.open(), 2u) << "a refused connection must not be counted";
}

TEST(connection_limit, a_released_ticket_gives_its_place_back) {
  connection_limit limit(1);
  connection_limit::ticket a = limit.try_acquire();
  ASSERT_TRUE(a);
  ASSERT_FALSE(limit.try_acquire());

  a.reset();

  EXPECT_EQ(limit.open(), 0u);
  EXPECT_TRUE(limit.try_acquire());
}

TEST(connection_limit, the_place_is_held_until_the_last_copy_goes) {
  // A connection's ticket is shared by whatever keeps the connection alive
  // (its pending reads and writes), so the count drops with the last of them.
  connection_limit limit(1);
  connection_limit::ticket a = limit.try_acquire();
  connection_limit::ticket copy = a;
  a.reset();
  EXPECT_EQ(limit.open(), 1u);
  copy.reset();
  EXPECT_EQ(limit.open(), 0u);
}

TEST(connection_limit, zero_means_no_ceiling) {
  connection_limit limit(0);
  std::vector<connection_limit::ticket> held;
  for (int i = 0; i < 1000; ++i) {
    held.push_back(limit.try_acquire());
    ASSERT_TRUE(held.back()) << "connection " << i;
  }
  EXPECT_EQ(limit.open(), 1000u);
}

TEST(connection_limit, a_ticket_outliving_the_limit_is_safe_to_release) {
  connection_limit::ticket survivor;
  {
    connection_limit limit(4);
    survivor = limit.try_acquire();
  }
  survivor.reset();  // must not touch the destroyed limit
  SUCCEED();
}
