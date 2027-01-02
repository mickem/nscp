// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_exporter.hpp"

#include <algorithm>
#include <memory>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>

namespace po = boost::program_options;

namespace exporters {

namespace {

// Everything a keyword reads is a copy held here: warning and critical are
// evaluated after the loop that built the record has moved on.
struct exporter_obj {
  std::string name, url, error, scrape_result;
  long long up = 0;  // 1 answered, 0 failed
  long long scrape_time = 0;
  long long lines = 0;

  std::string show() const { return name + ": " + scrape_result; }

  std::string get_name() const { return name; }
  std::string get_url() const { return url; }
  std::string get_error() const { return error; }
  std::string get_scrape_result() const { return scrape_result; }
  long long get_up() const { return up; }
  long long get_scrape_time() const { return scrape_time; }
  long long get_lines() const { return lines; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<exporter_obj>> exporter_context;
struct exporter_obj_handler : public exporter_context {
  exporter_obj_handler() {
    registry_.add_string_var("name", &exporter_obj::get_name, "The exporter's name: its name in the settings and in the URL it is served at")
        .add_string_var("url", &exporter_obj::get_url, "Where the agent reads the exporter's metrics")
        .add_string_var("error", &exporter_obj::get_error, "Why the scrape failed, empty when it did not")
        .add_string_var("scrape_result", &exporter_obj::get_scrape_result, "The scrape in words: how many lines arrived in how long, or why it failed");
    registry_.add_int_var("up", &exporter_obj::get_up, "1 when the exporter answered the scrape, 0 when it did not").no_perf();
    registry_.add_int_var("scrape_time", &exporter_obj::get_scrape_time, "How long the scrape took, in milliseconds").add_int_perf("ms", "", " scrape_time");
    registry_
        .add_int_var("lines", &exporter_obj::get_lines,
                     "How many lines the scrape returned that are neither blank nor comments. The answer is not parsed: this says how much came "
                     "back, not that it is valid")
        .add_int_perf("", "", " lines");
  }
};
typedef modern_filter::modern_filters<exporter_obj, exporter_obj_handler> exporter_filter;

}  // namespace

void check_exporter(const std::vector<target_config> &targets, const scraper &scrape, const PB::Commands::QueryRequestMessage::Request &request,
                    PB::Commands::QueryResponseMessage::Response *response) {
  modern_filter::data_container data;
  modern_filter::cli_helper<exporter_filter> filter_helper(request, response, data);
  std::vector<std::string> only;

  exporter_filter filter;
  // Critical: the exporter does not answer. Warning: it does, but slowly
  // enough that a scraper with a ten second timeout is close to giving up.
  filter_helper.add_options("scrape_time > 5000", "up = 0", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${list}", "${name}: ${scrape_result}", "${name}", "No exporters are configured", "");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("exporter", po::value<std::vector<std::string>>(&only), "Only check the named exporter (repeatable). The default is every configured exporter.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;

  for (const std::string &want : only) {
    const bool known = std::any_of(targets.begin(), targets.end(), [&want](const target_config &t) { return t.name == want; });
    if (!known) return nscapi::protobuf::functions::set_response_bad(*response, "No exporter named '" + want + "' is configured");
  }

  if (!filter_helper.build_filter(filter)) return;

  for (const target_config &target : targets) {
    if (!only.empty() && std::find(only.begin(), only.end(), target.name) == only.end()) continue;
    auto record = std::make_shared<exporter_obj>();
    record->name = target.name;
    record->url = target.url;
    const scrape_result result = scrape(target, kDefaultAccept);
    record->scrape_time = result.duration_ms;
    if (result.ok) {
      record->up = 1;
      record->lines = count_lines(result.body);
      record->scrape_result = std::to_string(record->lines) + " lines in " + std::to_string(result.duration_ms) + " ms";
    } else {
      record->error = result.error;
      record->scrape_result = "scrape failed: " + result.error;
    }
    filter.match(record);
  }

  filter_helper.post_process(filter);
}

}  // namespace exporters
