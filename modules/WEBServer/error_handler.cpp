// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "error_handler.hpp"

#include <algorithm>

void error_handler::add_message(bool is_error, const log_entry &message) {
  {
    const boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!lock.owns_lock()) return;
    // Numbered here, under the lock, so the order of the indices is the
    // order of the entries: get_messages_since hands out everything above
    // the highest index the caller has seen, which only works if no lower
    // index can arrive after a higher one.
    log_entries.push_back(message);
    log_entries.back().index = next_index_++;
    // Drop from the front rather than refusing the new entry: the buffer backs
    // a log *viewer*, and a viewer that stopped updating a thousand lines ago
    // is worse than one that cannot scroll all the way back. The error tally
    // and last_error_ below are deliberately not rewound - they count what the
    // agent reported, not what is still buffered.
    while (log_entries.size() > max_entries_) {
      log_entries.pop_front();
    }
    if (is_error) {
      error_count_++;
      last_error_ = message.message;
    }
  }
}
void error_handler::set_max_entries(std::size_t value) {
  const boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return;
  max_entries_ = value == 0 ? 1 : value;
  while (log_entries.size() > max_entries_) {
    log_entries.pop_front();
  }
}
bool error_handler::view_from_now(log_view &view) {
  const boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return false;
  view.first_index = next_index_;
  view.errors_before = error_count_;
  return true;
}
error_handler::status error_handler::get_status(const log_view &view) {
  status ret;
  const boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return ret;
  ret.error_count = error_count_ - view.errors_before;
  // The last error is the reader's to see only if it came after the mark.
  if (ret.error_count > 0) ret.last_error = last_error_;
  return ret;
}

template <typename Matches>
error_handler::log_list error_handler::get_page(const std::size_t position, const std::size_t ipp, std::size_t &count, Matches matches) {
  log_list ret;
  count = 0;
  const boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return ret;
  for (const log_entry &e : log_entries) {
    if (!matches(e)) continue;
    const std::size_t ordinal = count++;
    // Subtract rather than add: position + ipp can wrap for a huge page number.
    if (ordinal >= position && ordinal - position < ipp) ret.push_back(e);
  }
  return ret;
}

error_handler::log_list error_handler::get_messages(const log_view &view, const std::list<std::string> &levels, const std::size_t position,
                                                    const std::size_t ipp, std::size_t &count) {
  return get_page(position, ipp, count, [&](const log_entry &e) {
    return e.index >= view.first_index && (levels.empty() || std::find(levels.begin(), levels.end(), e.type) != levels.end());
  });
}

error_handler::log_list error_handler::get_messages_since(const log_view &view, const std::size_t since, const std::size_t position, const std::size_t ipp,
                                                          std::size_t &count) {
  return get_page(position, ipp, count, [&](const log_entry &e) { return e.index >= view.first_index && e.index > since; });
}
