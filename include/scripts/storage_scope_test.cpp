// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <scripts/storage_scope.hpp>

TEST(storage_scope, the_script_comes_first_and_the_context_is_kept_as_it_is) {
  EXPECT_EQ(scripts::storage_context("my_script", "state"), "my_script/state");
  EXPECT_EQ(scripts::storage_context("my_script", "a/b%c"), "my_script/a/b%c");
  EXPECT_EQ(scripts::storage_context("my_script", ""), "my_script/");
}

// The pairs a plain join would have made one context out of.
TEST(storage_scope, a_separator_in_the_script_name_cannot_pass_for_the_one_that_ends_it) {
  EXPECT_NE(scripts::storage_context("a/b", "c"), scripts::storage_context("a", "b/c"));
  EXPECT_EQ(scripts::storage_context("a/b", "c"), "a%2Fb/c");
  // ... nor can the escape be written out by hand.
  EXPECT_NE(scripts::storage_context("a%2Fb", "c"), scripts::storage_context("a/b", "c"));
  EXPECT_EQ(scripts::storage_context("a%2Fb", "c"), "a%252Fb/c");
  EXPECT_NE(scripts::storage_context("", "a/b"), scripts::storage_context("a", "b"));
}
