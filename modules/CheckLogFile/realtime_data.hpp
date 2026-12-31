// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once
#include <boost/filesystem/path.hpp>
#include <cstdint>
#include <list>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include "filter.hpp"

struct runtime_data {
  struct transient_data_impl {
    std::string path_;
    // Files that are not the ones read so far although they have the same name
    // (log rotation), so they are read from the start whatever their size.
    std::set<std::string> replaced_;
    transient_data_impl(std::string path, std::set<std::string> replaced = {}) : path_(std::move(path)), replaced_(std::move(replaced)) {}
    bool is_replaced(const boost::filesystem::path &file) const { return replaced_.count(file.string()) > 0; }
    std::string to_string() const { return path_; }
  };
  typedef logfile_filter::filter filter_type;
  typedef std::shared_ptr<transient_data_impl> transient_data_type;

  struct file_container {
    boost::filesystem::path file;
    boost::uintmax_t size;
    std::time_t time;
    // The first bytes of the file as last read, hashed. They tell a file that
    // grew from one that was emptied (or replaced) and has already grown past
    // `size`. Zero length: nothing to compare with.
    std::size_t head_len;
    std::uint64_t head;
    file_container() : size(0), time(0), head_len(0), head(0) {}
  };

  std::list<file_container> files;
  std::string column_split;
  std::string line_split;
  bool read_from_start;
  bool check_time;

  runtime_data() : read_from_start(false), check_time(false) {}
  void boot() {}
  void touch(boost::posix_time::ptime now);
  bool has_changed(transient_data_type) const;
  modern_filter::match_result process_item(filter_type &filter, transient_data_type);
  void set_split(std::string line, std::string column);
  void set_read_from_start(bool read_from_start_);
  void set_comparison(bool check_time_);

  void add_file(const boost::filesystem::path &path);

 private:
  bool has_changed(const file_container &fc) const;
};