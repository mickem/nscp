// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "realtime_data.hpp"

#include <algorithm>
#include <boost/filesystem.hpp>
#include <fstream>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <str/utils.hpp>

#include "bookmark_state.hpp"
#include "file_reader.hpp"

namespace {

// Remember the first bytes of `file`, of the `size` it had when it was read.
// Leaves the stream at an unspecified position.
void remember_head(std::istream &file, const boost::uintmax_t size, runtime_data::file_container &fc) {
  file.clear();
  file.seekg(0);
  const std::string head =
      check_logfile::file_reader::read_head(file, static_cast<std::size_t>(std::min<boost::uintmax_t>(size, check_logfile::bookmark::max_fingerprint_len)));
  fc.head_len = head.size();
  fc.head = check_logfile::bookmark::fnv1a(head.data(), head.size());
}

// Whether `file` still starts with what it started with when it was last read.
bool has_same_head(std::istream &file, const runtime_data::file_container &fc) {
  if (fc.head_len == 0) return true;
  const std::string head = check_logfile::file_reader::read_head(file, fc.head_len);
  return head.size() == fc.head_len && check_logfile::bookmark::fnv1a(head.data(), head.size()) == fc.head;
}

}  // namespace

void runtime_data::touch(boost::posix_time::ptime now) {
  // Only process_item() moves the position past data, since it is what reads
  // it. Taking the current size here would skip a line written after the last
  // read and before this call, which follows every alert and every `maximum
  // age` message.
  for (file_container &fc : files) {
    if (!boost::filesystem::exists(fc.file)) fc.size = 0;
  }
}

bool runtime_data::has_changed(const file_container &fc) const {
  if (!boost::filesystem::exists(fc.file)) {
    NSC_TRACE_ENABLED() { NSC_TRACE_MSG("File was not found: " + fc.file.string()); }
    return false;
  }
  if (check_time) {
    std::time_t time = boost::filesystem::last_write_time(fc.file);
    if (std::difftime(time, fc.time) != 0) {
      NSC_TRACE_ENABLED() { NSC_TRACE_MSG("File was changed (time): " + fc.file.string()); }
      return true;
    }
  } else {
    boost::uintmax_t sz = boost::filesystem::file_size(fc.file);
    if (sz != fc.size) {
      NSC_TRACE_ENABLED() { NSC_TRACE_MSG("File was changed (size): " + fc.file.string()); }
      return true;
    }
  }
  return false;
}

bool runtime_data::has_changed(transient_data_type data) const {
  for (const file_container &fc : files) {
    if (data->is_replaced(fc.file) || has_changed(fc)) {
      return true;
    }
  }
  return false;
}

void runtime_data::add_file(const boost::filesystem::path &path) {
  try {
    file_container fc;
    if (boost::filesystem::exists(path)) {
      fc.file = path;
      fc.size = boost::filesystem::file_size(fc.file);
      if (boost::filesystem::is_regular_file(path)) {
        std::ifstream file(path.string().c_str(), std::ios::in | std::ios::binary);
        if (file.is_open()) remember_head(file, fc.size, fc);
      }
    } else {
      fc.file = path;
      fc.size = 0;
    }
    files.push_back(fc);
  } catch (std::exception &e) {
    NSC_LOG_ERROR("Failed to add " + path.string() + ": " + utf8::utf8_from_native(e.what()));
  }
}

modern_filter::match_result runtime_data::process_item(filter_type &filter, transient_data_type data) {
  modern_filter::match_result ret;
  for (file_container &c : files) {
    // Rotated away and not back yet. file_size() would throw and take the
    // filter's other files with it.
    if (!boost::filesystem::exists(c.file)) continue;
    if (data->is_replaced(c.file)) c.size = 0;
    boost::uintmax_t sz = boost::filesystem::file_size(c.file);
    if (sz == 0) {
      NSC_TRACE_ENABLED() { NSC_TRACE_MSG("File was zero, no point in reading it: " + c.file.string()); }
      // Track empty so a future write past offset 0 produces "new" data.
      c.size = 0;
      c.head_len = 0;
      c.time = boost::filesystem::last_write_time(c.file);
      continue;
    }
    if (!has_changed(c)) {
      NSC_TRACE_ENABLED() { NSC_TRACE_MSG("File was unchanged, no point in reading it: " + c.file.string()); }
      continue;
    }

    std::ifstream file(c.file.string().c_str(), std::ios::in | std::ios::binary);
    if (file.is_open() && !has_same_head(file, c)) {
      NSC_TRACE_ENABLED() { NSC_TRACE_MSG("File was emptied or replaced, reading it from the start: " + c.file.string()); }
      c.size = 0;
    }

    // Decide where to start reading BEFORE we update `c.size`, otherwise the
    // previous-end offset is lost and we would always re-read the whole file.
    const check_logfile::file_reader::seek_decision decision = check_logfile::file_reader::compute_seek(c.size, sz, read_from_start);

    // Update bookkeeping for the next round regardless of what we end up
    // reading this round. A read moves the size on to where it ended.
    c.time = boost::filesystem::last_write_time(c.file);
    c.size = sz;

    if (decision.skip) {
      NSC_TRACE_ENABLED() { NSC_TRACE_MSG("No new content to read in: " + c.file.string()); }
      continue;
    }

    if (file.is_open()) {
      remember_head(file, sz, c);
      const std::string effective_line_split = line_split.empty() ? std::string("\n") : line_split;
      // The position is where the read ended, not the size measured before it:
      // what was appended in between has been read too, and would be reported a
      // second time by the next look.
      c.size = check_logfile::file_reader::read_records(file, decision.offset, effective_line_split, [&](const std::string &line) {
        if (line.empty()) return;
        std::list<std::string> chunks = str::utils::split_lst(line, utf8::cvt<std::string>(column_split));
        std::shared_ptr<logfile_filter::filter_obj> record(new logfile_filter::filter_obj(c.file.string(), line, chunks));
        ret.append(filter.match(record));
      });
      file.close();
    } else {
      NSC_LOG_ERROR("Failed to open file: " + c.file.string());
    }
  }
  return ret;
}

void runtime_data::set_read_from_start(bool read_from_start_) {
  read_from_start = read_from_start_;
  if (read_from_start) {
    check_time = true;
  }
}
void runtime_data::set_comparison(bool check_time_) { check_time = check_time_; }

void runtime_data::set_split(std::string line, std::string column) {
  if (column.empty())
    column_split = "\t";
  else
    column_split = column;
  str::utils::replace(column_split, "\\t", "\t");
  str::utils::replace(column_split, "\\n", "\n");
  std::size_t len = column_split.size();
  if (len == 0) column_split = " ";
  if (len > 2 && column_split[0] == '\"' && column_split[len - 1] == '\"') column_split = column_split.substr(1, len - 2);

  if (line.empty())
    line_split = "\n";
  else
    line_split = line;
  str::utils::replace(line_split, "\\t", "\t");
  str::utils::replace(line_split, "\\n", "\n");
  len = line_split.size();
  if (len == 0) line_split = "\n";
  if (len > 2 && line_split[0] == '\"' && line_split[len - 1] == '\"') line_split = line_split.substr(1, len - 2);
}