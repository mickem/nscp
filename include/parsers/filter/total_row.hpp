// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// A total over the records a check reports: one more record, made by the
// check, that adds up the others (check_network's `total=true`).
//
// The filter keeps its meaning - it says which records the check is about -
// so it also says which records the total adds up. That leaves two things the
// check's one filter engine cannot do by itself:
//
//   - let the total through. It is not a record the filter was written for
//     (`speed_bps > 0` is false for a sum), so the check's engine runs the
//     filter with "or <marker>" added, where the marker is a keyword that is
//     true on the total alone;
//   - with `total=only`, choose the records to add up without reporting them.
//     A second engine, built from the filter as it was written, does that.
//
// The filter the helper holds (data.filter_string) is left as it was written:
// it is what show-query prints, and a query copied from there has to run as
// the same check. The widened filter only replaces the engine, in build().
//
// Usage, between parse_options() and post_process():
//
//   modern_filter::total_row::mode mode;
//   if (!modern_filter::total_row::parse_mode(text, mode)) ...refuse...
//   if (!filter_helper.build_filter(filter)) return;
//   modern_filter::total_row::selector<filter_type> totals(mode, data.filter_string, "is_total = 1");
//   if (!totals.build(filter, data.debug, error)) ...refuse...
//   for each record:
//     if (totals.adds_up() && totals.selects(filter, record)) ...add it to the sum...
//     if (totals.reports_records()) filter.match(record);
//   if (totals.has_total()) filter.match(the sum);
//
// A total of no records is not reported: the check then has nothing to say,
// and its empty state says so, as it does without a total. A zero that reads
// OK would hide a collector with no data and an interface that went away.

#include <cstddef>
#include <memory>
#include <parsers/where/engine.hpp>
#include <string>
#include <vector>

namespace modern_filter {
namespace total_row {

enum mode {
  off,           // no total: the check as it always was
  with_records,  // the records, and their total as one more
  only           // the total alone
};

// "false" / "true" / "only", and the other spellings a boolean option takes.
// False for anything else.
inline bool parse_mode(const std::string &text, mode &out) {
  std::string value;
  for (const char c : text) value += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  if (value.empty() || value == "false" || value == "0" || value == "no" || value == "off") {
    out = off;
  } else if (value == "true" || value == "1" || value == "yes" || value == "on") {
    out = with_records;
  } else if (value == "only") {
    out = only;
  } else {
    return false;
  }
  return true;
}

// The filter as the user wrote it: without the "none" that switches a default
// off, and without empty entries.
inline std::vector<std::string> written_filters(const std::vector<std::string> &filters) {
  std::vector<std::string> out;
  for (const std::string &filter : filters) {
    if (!filter.empty() && filter != "none") out.push_back(filter);
  }
  return out;
}

// The filter the check's own engine runs with: the written one widened to let
// the total through, or the total alone.
inline std::vector<std::string> engine_filters(const mode m, const std::vector<std::string> &written, const std::string &marker) {
  if (m == off) return written;
  if (m == only) return std::vector<std::string>{marker};
  std::vector<std::string> out;
  for (const std::string &filter : written) out.push_back("(" + filter + ") or " + marker);
  return out;
}

template <class TFilter>
class selector {
 public:
  // `filter_strings` is the helper's data.filter_string.
  selector(const mode m, const std::vector<std::string> &filter_strings, const std::string &marker)
      : mode_(m), written_(written_filters(filter_strings)), marker_(marker) {}

  bool adds_up() const { return mode_ != off; }
  bool reports_records() const { return mode_ != only; }
  // Whether there is a total to report: one was asked for, and at least one
  // record was added to it.
  bool has_total() const { return mode_ != off && selected_ > 0; }

  // Call after build_filter(): replaces the filter's engine with the widened
  // one. False, with `error` set, when the filter as written is not valid.
  bool build(TFilter &filter, const bool debug, std::string &error) {
    if (mode_ == off) return true;
    if (!written_.empty()) {
      engine_.reset(new parsers::where::engine(written_, filter.get_error_handler(debug)));
      if (!engine_->validate(filter.context)) return refuse(error);
    }
    const std::vector<std::string> widened = engine_filters(mode_, written_, marker_);
    if (widened.empty()) return true;
    filter.engine_filter.reset(new parsers::where::engine(widened, filter.get_error_handler(debug)));
    if (!filter.engine_filter->validate(filter.context)) return refuse(error);
    return true;
  }

  // Whether the filter as written keeps this record, and so whether it counts
  // towards the total. Call it once for each record that is added up. A filter
  // that fails on the record is reported by the check like any other
  // evaluation error (modern_filters::keeps).
  template <class TRecord>
  bool selects(TFilter &filter, const TRecord &record) {
    if (engine_ && !filter.keeps(engine_, record)) return false;
    ++selected_;
    return true;
  }

 private:
  // Names the filter the operator wrote, not the widened one.
  bool refuse(std::string &error) {
    error = "Filter expression is not valid: ";
    for (std::size_t i = 0; i < written_.size(); ++i) error += (i == 0 ? "" : ", ") + written_[i];
    engine_.reset();
    return false;
  }

  mode mode_;
  std::size_t selected_ = 0;
  std::vector<std::string> written_;
  std::string marker_;
  std::shared_ptr<parsers::where::engine> engine_;
};

}  // namespace total_row
}  // namespace modern_filter
