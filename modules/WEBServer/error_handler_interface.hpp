// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cstddef>
#include <list>
#include <string>
#include <vector>

struct error_handler_interface {
  virtual ~error_handler_interface() = default;
  struct log_entry {
    // The store numbers the entry when it takes it (error_handler::add_message).
    unsigned long index = 0;
    int line = 0;
    std::string type;
    std::string file;
    std::string message;
    std::string date;
  };

  struct status {
    status() : error_count(0) {}
    std::string last_error;
    unsigned int error_count;
  };

  typedef std::vector<log_entry> log_list;

  // Where one reader's view of the log starts. Clearing the log moves this
  // mark for the reader who asked and removes nothing, so nobody can empty the
  // log for everybody else. The default is a reader who never cleared it.
  struct log_view {
    // The first entry the reader still sees.
    std::size_t first_index = 0;
    // The errors reported before that entry, which the reader's tally leaves out.
    unsigned int errors_before = 0;
  };

  virtual void add_message(bool is_error, const log_entry &message) = 0;
  // Set `view` to one that starts after everything logged so far. False, with
  // `view` untouched, when the log could not be read.
  virtual bool view_from_now(log_view &view) = 0;
  // Both return the entries [position, position + ipp) of those that match,
  // counted from 0, and set `count` to the number that match.
  virtual log_list get_messages(const log_view &view, const std::list<std::string> &levels, std::size_t position, std::size_t ipp, std::size_t &count) = 0;
  virtual log_list get_messages_since(const log_view &view, std::size_t since, std::size_t position, std::size_t ipp, std::size_t &count) = 0;
  virtual status get_status(const log_view &view) = 0;
};