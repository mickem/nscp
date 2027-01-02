// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_pressure.h"

#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <str/no_locale.hpp>

namespace pressure_check {

filter_obj_handler::filter_obj_handler() {
  typedef std::shared_ptr<filter_obj> row;
  typedef boost::optional<double> (filter_obj::*getter)(double pressure::stall::*) const;

  registry_.add_string_var("resource", &filter_obj::get_resource, "The resource tasks wait for: cpu, memory or io");

  // Percentages with the two decimals the kernel reports.
  const auto add = [this](const std::string &key, getter get, double pressure::stall::*window, const std::string &description) {
    registry_.add_optional_float_var(
        key, [get, window](row obj) { return ((*obj).*get)(window); },
        [get, window](row obj) { return str::no_locale::fixed(((*obj).*get)(window).value(), 2); }, "unknown", description);
    registry_.add_float_perf("%", "", "_" + key);
  };
  const std::string some = "Percentage of time at least one task was stalled on the resource, over the last ";
  const std::string full = "Percentage of time every non-idle task was stalled on the resource at once, over the last ";
  const std::string full_note = " (always 0 for cpu; 'unknown' where the kernel does not report it, as for cpu before Linux 5.13)";
  add("some_avg10", &filter_obj::some, &pressure::stall::avg10, some + "10 seconds");
  add("some_avg60", &filter_obj::some, &pressure::stall::avg60, some + "60 seconds");
  add("some_avg300", &filter_obj::some, &pressure::stall::avg300, some + "300 seconds");
  add("full_avg10", &filter_obj::full, &pressure::stall::avg10, full + "10 seconds" + full_note);
  add("full_avg60", &filter_obj::full, &pressure::stall::avg60, full + "60 seconds" + full_note);
  add("full_avg300", &filter_obj::full, &pressure::stall::avg300, full + "300 seconds" + full_note);
}

void check_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                const std::vector<pressure::resource> &resources, const std::string &unavailable) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  filter_type filter;
  // No default thresholds: how much stalling is normal depends on the
  // workload (a backup host waits for its disks all night).
  filter_helper.add_options("", "", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${list}", "${resource} ${some_avg60}% some, ${full_avg60}% full", "${resource}", "No resource matches the filter", "");
  filter_helper.set_default_perf_config("extra(some_avg10;some_avg60;some_avg300;full_avg10;full_avg60;full_avg300)");

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;

  if (resources.empty()) return nscapi::protobuf::functions::set_response_bad(*response, unavailable);

  for (const pressure::resource &r : resources) {
    filter.match(std::make_shared<filter_obj>(r));
  }
  filter_helper.post_process(filter);
}

void check_pressure(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_from(request, response, pressure::read_resources(), pressure::unavailable_reason());
}

}  // namespace pressure_check
