// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The in-memory log buffer behind /api/v2/logs and the "last error" badge.
//
// The basics are the error tally the status
// endpoint reports, and the paging the log viewer scrolls with. The three
// listings (unfiltered, level-filtered, and "everything since index N") page the
// same way. A third concern is the view: clearing the log moves the mark one
// reader starts from and removes nothing.

#include "error_handler.hpp"

#include <gtest/gtest.h>

#include <list>
#include <string>
#include <vector>

namespace {

// A reader who never cleared the log.
const error_handler_interface::log_view kAll;

error_handler_interface::log_entry entry(const unsigned long index, const std::string &type, const std::string &message) {
  error_handler_interface::log_entry e;
  e.index = index;
  e.line = 1;
  e.type = type;
  e.file = "test.cpp";
  e.message = message;
  e.date = "2026-01-01 00:00:00";
  return e;
}

// Fills the handler with `count` entries indexed 0..count-1, alternating
// between "info" and "error" so the level filter has something to bite on.
void fill(error_handler &handler, const unsigned long count) {
  for (unsigned long i = 0; i < count; ++i) {
    const bool is_error = (i % 2) == 1;
    handler.add_message(is_error, entry(i, is_error ? "error" : "info", "message " + std::to_string(i)));
  }
}

std::vector<std::string> messages_of(const error_handler_interface::log_list &list) {
  std::vector<std::string> out;
  for (const auto &e : list) out.push_back(e.message);
  return out;
}

}  // namespace

// --- the error tally ---------------------------------------------------------

TEST(ErrorHandlerStatus, StartsClean) {
  error_handler handler;
  const error_handler::status status = handler.get_status(kAll);
  EXPECT_EQ(status.error_count, 0u);
  EXPECT_EQ(status.last_error, "");
}

TEST(ErrorHandlerStatus, OnlyErrorsAreCounted) {
  // Every log line is buffered, but the badge counts errors: a debug-level
  // daemon would otherwise show thousands of "errors".
  error_handler handler;
  handler.add_message(false, entry(0, "info", "hello"));
  handler.add_message(true, entry(1, "error", "boom"));
  handler.add_message(false, entry(2, "debug", "chatter"));

  const error_handler::status status = handler.get_status(kAll);
  EXPECT_EQ(status.error_count, 1u);
  EXPECT_EQ(status.last_error, "boom");

  std::size_t count = 0;
  EXPECT_EQ(handler.get_messages(kAll, {}, 0, 10, count).size(), 3u);
}

TEST(ErrorHandlerStatus, TheLastErrorIsTheMostRecentOne) {
  error_handler handler;
  handler.add_message(true, entry(0, "error", "first"));
  handler.add_message(true, entry(1, "error", "second"));

  const error_handler::status status = handler.get_status(kAll);
  EXPECT_EQ(status.error_count, 2u);
  EXPECT_EQ(status.last_error, "second");
}

TEST(ErrorHandlerStatus, ANonErrorDoesNotClearTheLastError) {
  // The badge stays until the reader clears it; a later info line must not
  // quietly hide that something went wrong.
  error_handler handler;
  handler.add_message(true, entry(0, "error", "boom"));
  handler.add_message(false, entry(1, "info", "carrying on"));

  EXPECT_EQ(handler.get_status(kAll).last_error, "boom");
}

// --- clearing, one reader at a time -------------------------------------------

TEST(ErrorHandlerView, ClearingHidesTheLogFromThatReaderOnly) {
  error_handler handler;
  fill(handler, 4);
  error_handler::log_view cleared;
  ASSERT_TRUE(handler.view_from_now(cleared));

  EXPECT_EQ(handler.get_status(cleared).error_count, 0u);
  EXPECT_EQ(handler.get_status(cleared).last_error, "");
  std::size_t count = 1;
  EXPECT_TRUE(handler.get_messages(cleared, {}, 0, 10, count).empty());
  EXPECT_EQ(count, 0u);

  EXPECT_EQ(handler.get_status(kAll).error_count, 2u);
  EXPECT_EQ(handler.get_status(kAll).last_error, "message 3");
  EXPECT_EQ(handler.get_messages(kAll, {}, 0, 10, count).size(), 4u);
}

TEST(ErrorHandlerView, AClearedReaderSeesWhatIsLoggedAfterwards) {
  error_handler handler;
  fill(handler, 4);
  error_handler::log_view cleared;
  ASSERT_TRUE(handler.view_from_now(cleared));
  handler.add_message(false, entry(0, "info", "new info"));
  handler.add_message(true, entry(0, "error", "new error"));

  std::size_t count = 0;
  EXPECT_EQ(messages_of(handler.get_messages(cleared, {}, 0, 10, count)), (std::vector<std::string>{"new info", "new error"}));
  EXPECT_EQ(count, 2u);
  EXPECT_EQ(messages_of(handler.get_messages(cleared, {}, 1, 10, count)), (std::vector<std::string>{"new error"}));
  EXPECT_EQ(messages_of(handler.get_messages(cleared, {"error"}, 0, 10, count)), (std::vector<std::string>{"new error"}));
  EXPECT_EQ(messages_of(handler.get_messages_since(cleared, 0, 0, 10, count)), (std::vector<std::string>{"new info", "new error"}));
  EXPECT_EQ(handler.get_status(cleared).error_count, 1u);
  EXPECT_EQ(handler.get_status(cleared).last_error, "new error");
}

TEST(ErrorHandlerView, TheMarkSurvivesEntriesFallingOffTheFront) {
  error_handler handler;
  handler.set_max_entries(2);
  fill(handler, 4);
  error_handler::log_view cleared;
  ASSERT_TRUE(handler.view_from_now(cleared));
  handler.add_message(false, entry(0, "info", "new"));

  std::size_t count = 0;
  EXPECT_EQ(messages_of(handler.get_messages(cleared, {}, 0, 10, count)), (std::vector<std::string>{"new"}));
  // Overflow far enough that everything at the mark is gone too.
  fill(handler, 3);
  EXPECT_EQ(handler.get_messages(cleared, {}, 0, 10, count).size(), 2u);
}

// --- the size cap ------------------------------------------------------------

TEST(ErrorHandlerCap, KeepsTheNewestEntriesOnceFull) {
  // The buffer is fed by every log line in the agent, including the error
  // logged for each *rejected* request - which an unauthenticated peer can
  // produce at will. It therefore has to be a ring rather than a list that
  // only a logged-in admin can empty.
  error_handler handler;
  handler.set_max_entries(4);
  fill(handler, 6);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 0, 10, count);

  EXPECT_EQ(count, 4u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 2", "message 3", "message 4", "message 5"}));
}

TEST(ErrorHandlerCap, TheDefaultCapIsAThousandEntries) {
  error_handler handler;
  fill(handler, error_handler::kDefaultMaxEntries + 10);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 0, 1, count);

  EXPECT_EQ(count, error_handler::kDefaultMaxEntries);
  ASSERT_EQ(page.size(), 1u);
  EXPECT_EQ(page.front().message, "message 10");  // the first ten fell off the front
}

TEST(ErrorHandlerCap, DroppedEntriesDoNotRewindTheErrorTally) {
  // The badge reports what the agent reported, not what is still buffered:
  // an error scrolling out of the ring must not make the count go down.
  error_handler handler;
  handler.set_max_entries(2);
  handler.add_message(true, entry(0, "error", "boom"));
  fill(handler, 4);

  const error_handler::status status = handler.get_status(kAll);
  EXPECT_EQ(status.error_count, 3u);  // "boom" plus the two odd-indexed errors
  EXPECT_EQ(status.last_error, "message 3");
}

TEST(ErrorHandlerCap, LoweringTheCapTrimsWhatIsAlreadyBuffered) {
  error_handler handler;
  fill(handler, 6);
  handler.set_max_entries(2);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 0, 10, count);
  EXPECT_EQ(count, 2u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 4", "message 5"}));
}

TEST(ErrorHandlerCap, ACapOfZeroStillKeepsTheMostRecentEntry) {
  // Refusing to store anything would make the log view permanently empty,
  // which reads as "the agent logged nothing" rather than "misconfigured".
  error_handler handler;
  handler.set_max_entries(0);
  fill(handler, 3);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 0, 10, count);
  EXPECT_EQ(count, 1u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 2"}));
}

// --- unfiltered paging -------------------------------------------------------

TEST(ErrorHandlerPaging, UnfilteredPagingIsZeroBasedAndHalfOpen) {
  error_handler handler;
  fill(handler, 10);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 2, 3, count);

  EXPECT_EQ(count, 10u);  // the total, so the viewer can size its scrollbar
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 2", "message 3", "message 4"}));
}

TEST(ErrorHandlerPaging, UnfilteredTheLastPageIsShortRatherThanPadded) {
  error_handler handler;
  fill(handler, 10);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 8, 5, count);

  EXPECT_EQ(count, 10u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 8", "message 9"}));
}

TEST(ErrorHandlerPaging, UnfilteredAPositionPastTheEndIsEmptyRatherThanOutOfRange) {
  // The viewer can ask for a page that no longer exists (entries were reset
  // between requests); reading past the end of the buffer would be a crash.
  error_handler handler;
  fill(handler, 3);

  std::size_t count = 0;
  EXPECT_TRUE(handler.get_messages(kAll, {}, 3, 10, count).empty());
  EXPECT_EQ(count, 3u);
  EXPECT_TRUE(handler.get_messages(kAll, {}, 99, 10, count).empty());
  EXPECT_EQ(count, 3u);
}

TEST(ErrorHandlerPaging, UnfilteredAWholePageFitsExactly) {
  error_handler handler;
  fill(handler, 4);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {}, 0, 4, count);
  EXPECT_EQ(count, 4u);
  EXPECT_EQ(page.size(), 4u);
}

// --- level-filtered paging ---------------------------------------------------

TEST(ErrorHandlerPaging, TheLevelFilterKeepsOnlyTheRequestedTypes) {
  error_handler handler;
  fill(handler, 6);  // 0,2,4 = info; 1,3,5 = error

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {"error"}, 0, 10, count);

  EXPECT_EQ(count, 3u);  // the number of *matching* entries, not the total
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 1", "message 3", "message 5"}));
}

TEST(ErrorHandlerPaging, SeveralLevelsCanBeRequestedAtOnce) {
  error_handler handler;
  handler.add_message(false, entry(0, "debug", "d"));
  handler.add_message(false, entry(1, "info", "i"));
  handler.add_message(true, entry(2, "error", "e"));

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages(kAll, {"info", "error"}, 0, 10, count);

  EXPECT_EQ(count, 2u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"i", "e"}));
}

TEST(ErrorHandlerPaging, ALevelNothingMatchesYieldsAnEmptyPage) {
  error_handler handler;
  fill(handler, 4);

  std::size_t count = 1;
  EXPECT_TRUE(handler.get_messages(kAll, {"critical"}, 0, 10, count).empty());
  EXPECT_EQ(count, 0u);
}

TEST(ErrorHandlerPaging, FilteredPagesNeitherOverlapNorSkip) {
  // Page 2 used to start with the last entry of page 1, and hold one too many.
  error_handler handler;
  fill(handler, 10);  // five "error" entries: 1,3,5,7,9

  std::size_t count = 0;
  EXPECT_EQ(messages_of(handler.get_messages(kAll, {"error"}, 0, 2, count)), (std::vector<std::string>{"message 1", "message 3"}));
  EXPECT_EQ(messages_of(handler.get_messages(kAll, {"error"}, 2, 2, count)), (std::vector<std::string>{"message 5", "message 7"}));
  EXPECT_EQ(messages_of(handler.get_messages(kAll, {"error"}, 4, 2, count)), (std::vector<std::string>{"message 9"}));
  EXPECT_EQ(count, 5u);
}

// --- "everything since" paging ----------------------------------------------

TEST(ErrorHandlerSince, ReturnsOnlyEntriesStrictlyAfterTheGivenIndex) {
  // The log viewer polls with the highest index it has already rendered, so
  // that entry itself must not come back and be drawn twice.
  error_handler handler;
  fill(handler, 5);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages_since(kAll, 2, 0, 10, count);

  EXPECT_EQ(count, 2u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 3", "message 4"}));
}

TEST(ErrorHandlerSince, SinceZeroSkipsTheFirstEntry) {
  // A consequence of the strict comparison and of indices starting at 0: a
  // caller that means "everything" cannot spell it as since=0.
  error_handler handler;
  fill(handler, 3);

  std::size_t count = 0;
  const error_handler::log_list page = handler.get_messages_since(kAll, 0, 0, 10, count);

  EXPECT_EQ(count, 2u);
  EXPECT_EQ(messages_of(page), (std::vector<std::string>{"message 1", "message 2"}));
}

TEST(ErrorHandlerSince, NothingNewIsAnEmptyPage) {
  error_handler handler;
  fill(handler, 3);

  std::size_t count = 1;
  EXPECT_TRUE(handler.get_messages_since(kAll, 99, 0, 10, count).empty());
  EXPECT_EQ(count, 0u);
}

TEST(ErrorHandlerSince, PagesNeitherOverlapNorSkip) {
  error_handler handler;
  fill(handler, 6);

  std::size_t count = 0;
  EXPECT_EQ(messages_of(handler.get_messages_since(kAll, 0, 0, 2, count)), (std::vector<std::string>{"message 1", "message 2"}));
  EXPECT_EQ(messages_of(handler.get_messages_since(kAll, 0, 2, 2, count)), (std::vector<std::string>{"message 3", "message 4"}));
  EXPECT_EQ(messages_of(handler.get_messages_since(kAll, 0, 4, 2, count)), (std::vector<std::string>{"message 5"}));
  EXPECT_EQ(count, 5u);  // entries 1..5 are newer than index 0
}
