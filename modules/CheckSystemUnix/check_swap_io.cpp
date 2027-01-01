// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_swap_io.h"

#include <boost/program_options.hpp>
#include <chrono>
#include <locale>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <sstream>
#include <thread>

namespace po = boost::program_options;

namespace swap_io_check {

namespace {
double rate_of(unsigned long long cur, unsigned long long prev, double dt) {
  if (cur < prev || dt <= 0) return 0.0;
  return static_cast<double>(cur - prev) / dt;
}
}  // namespace

vmstat_swap parse_vmstat_swap(const std::string &content) {
  vmstat_swap out;
  std::istringstream lines(content);
  std::string line;
  bool have_in = false, have_out = false;
  while (std::getline(lines, line)) {
    std::istringstream is(line);
    is.imbue(std::locale("C"));
    std::string key;
    is >> key;
    if (key == "pswpin") {
      is >> out.pswpin;
      have_in = true;
    } else if (key == "pswpout") {
      is >> out.pswpout;
      have_out = true;
    }
  }
  out.valid = have_in && have_out;
  return out;
}

long long count_swaps(const std::string &proc_swaps_content) {
  std::istringstream lines(proc_swaps_content);
  std::string line;
  long long count = 0;
  bool first = true;
  while (std::getline(lines, line)) {
    if (first) {  // header: "Filename  Type  Size  Used  Priority"
      first = false;
      continue;
    }
    if (!line.empty()) ++count;
  }
  return count;
}

swap_obj compute_swap_io(const vmstat_swap &prev, const vmstat_swap &cur, double elapsed_seconds, long long swap_count, long long page_size) {
  swap_obj o;
  o.swap_count = swap_count;
  o.swap_in = rate_of(cur.pswpin, prev.pswpin, elapsed_seconds);
  o.swap_out = rate_of(cur.pswpout, prev.pswpout, elapsed_seconds);
  o.swap_in_bytes = static_cast<long long>(o.swap_in * static_cast<double>(page_size));
  o.swap_out_bytes = static_cast<long long>(o.swap_out * static_cast<double>(page_size));
  o.swap_in_total_bytes = static_cast<long long>(cur.pswpin) * page_size;
  o.swap_out_total_bytes = static_cast<long long>(cur.pswpout) * page_size;
  return o;
}

filter_obj_handler::filter_obj_handler() {
  registry_.add_string_var("name", &swap_obj::get_name, "Always 'swap' (single aggregate row)");
  registry_.add_int_var("swap_count", &swap_obj::get_swap_count,
                        "Number of active swap devices (on macOS 1 while the dynamic swap files are in use, else 0)");
  // Perf is emitted via the extra() perf-config; the default perf generator
  // names each metric "io_<keyword>" (e.g. io_swap_in, io_swap_in_bytes).
  registry_.add_optional_float_var("swap_in", [](auto obj) { return obj->get_swap_in(); }, nullptr, "unknown", "Pages swapped in per second");
  registry_.add_optional_float_var("swap_out", [](auto obj) { return obj->get_swap_out(); }, nullptr, "unknown", "Pages swapped out per second");
  registry_.add_optional_int_var(
      "swap_in_bytes", [](auto obj) { return obj->get_swap_in_bytes(); }, "unknown", "Bytes swapped in per second (pages x page size)");
  registry_.add_optional_int_var(
      "swap_out_bytes", [](auto obj) { return obj->get_swap_out_bytes(); }, "unknown", "Bytes swapped out per second (pages x page size)");
  registry_.add_int_var("swap_in_total_bytes", &swap_obj::get_swap_in_total_bytes, "Bytes swapped in since boot (Linux and macOS)");
  registry_.add_int_var("swap_out_total_bytes", &swap_obj::get_swap_out_total_bytes, "Bytes swapped out since boot (Linux and macOS)");
}

namespace {
const char *const kRateSyntax = "${swap_count} swap device(s) in ${swap_in} pages/s, out ${swap_out} pages/s";
const char *const kRatePerf = "extra(swap_in;swap_out;swap_in_bytes;swap_out_bytes)";
const char *const kTotalSyntax = "${swap_count} swap device(s) in ${swap_in_total_bytes} bytes, out ${swap_out_total_bytes} bytes since boot";
const char *const kTotalPerf = "extra(swap_in_total_bytes;swap_out_total_bytes)";
}  // namespace

void check_swap_io_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                        const swap_source &source) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  bool rates = true;

  filter_type filter;
  filter_helper.add_options("", "", "", filter.get_filter_syntax(), "ignored");
  filter_helper.add_syntax("${status}: ${list}", kRateSyntax, "io", "", "");
  filter_helper.set_default_perf_config(kRatePerf);
  // clang-format off
  filter_helper.get_desc().add_options()
    ("rates", po::value<bool>(&rates)->implicit_value(true)->default_value(true),
     "Measure the per-second rates, which takes a second. With rates=false the check answers at once with the bytes swapped since boot "
     "(swap_in_total_bytes, swap_out_total_bytes), and the per-second keywords are unknown.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  if (!rates) {
    // The defaults show the rates; what the request chose itself stands.
    if (data.syntax_detail == kRateSyntax) data.syntax_detail = kTotalSyntax;
    if (data.perf_config == kRatePerf) data.perf_config = kTotalPerf;
  }

  if (!filter_helper.build_filter(filter)) return;

  swap_sample prev, cur;
  std::string error;
  double elapsed = 0;
  if (!source.read(prev, error)) return nscapi::protobuf::functions::set_response_bad(*response, error);
  if (rates) {
    elapsed = source.wait();
    if (!source.read(cur, error)) return nscapi::protobuf::functions::set_response_bad(*response, error);
  } else {
    cur = prev;
  }

  const std::shared_ptr<swap_obj> record(new swap_obj(compute_swap_io(prev.counters, cur.counters, elapsed, source.swap_count(), cur.page_size)));
  record->has_rates = rates;
  filter.match(record);

  filter_helper.post_process(filter);
}

void check_swap_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  swap_source live;
  live.read = read_swap_sample;
  live.swap_count = read_swap_count;
  live.wait = []() {
    // The interval actually slept: a late wake-up would overstate the rates.
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  };
  check_swap_io_from(request, response, live);
}

}  // namespace swap_io_check
