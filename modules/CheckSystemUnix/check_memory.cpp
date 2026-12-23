// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_memory.h"

#include <boost/assign.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/where/helpers.hpp>
#include <str/saturate.hpp>

#include "realtime_thread.hpp"

namespace po = boost::program_options;

using namespace parsers::where;
namespace check_memory {

namespace check_mem_filter {

node_type calculate_free(std::shared_ptr<filter_obj> object, evaluation_context context, node_type subject) {
  helpers::read_arg_type value = helpers::read_arguments(context, subject, "%");
  double number = value.get<1>();
  std::string unit = value.get<2>();

  // In double, capped into a long long at the end, as check_drive does: a
  // large percentage or a size in the upper units (an exabyte is 2^60) does
  // not fit, and converting the double straight into a long long would be
  // undefined behaviour.
  if (unit == "%") {
    number = static_cast<double>(object->get_total()) * number / 100.0;
  } else {
    number = parsers::where::helpers::apply_byte_unit(context, number, unit);
  }
  return factory::create_int(str::to_int64_saturating(number));
}

long long get_zero() { return 0; }

filter_obj_handler::filter_obj_handler() {
  static constexpr value_type type_custom_used = type_custom_int_1;
  static constexpr value_type type_custom_free = type_custom_int_2;

  registry_.add_string_var("type", &filter_obj::get_type, "The type of memory to check");
  // clang-format off
  registry_
      .add_int_legacy()
        ("size", [] (auto obj, auto context) { return obj->get_total(); }, "Total size of memory")
        ("free", type_custom_free, [] (auto obj, auto context) { return obj->get_free(); }, "Free memory in bytes (g,m,k,b) or percentages %")
          .add_scaled_byte([] (auto obj, auto context) { return get_zero(); }, [] (auto obj, auto context) { return obj->get_total(); })
          .add_percentage([] (auto obj, auto context) { return obj->get_total(); }, "", " %")
        ("used", type_custom_used, [] (auto obj, auto context) { return obj->get_used(); }, "Used memory in bytes (g,m,k,b) or percentages %")
          .add_scaled_byte([] (auto obj, auto context) { return get_zero(); }, [] (auto obj, auto context) { return obj->get_total(); })
          .add_percentage([] (auto obj, auto context) { return obj->get_total(); }, "", " %")
      ;
  // clang-format on
  registry_.add_human_string_context("size", &filter_obj::get_total_human, "")
      .add_human_string_context("free", &filter_obj::get_free_human, "")
      .add_human_string_context("used", &filter_obj::get_used_human, "");

  registry_.add_converter(type_custom_free, &calculate_free).add_converter(type_custom_used, &calculate_free);
}
}  // namespace check_mem_filter

void check_memory(std::shared_ptr<pdh_thread> collector, const PB::Commands::QueryRequestMessage::Request &request,
                  PB::Commands::QueryResponseMessage::Response *response) {
  typedef check_mem_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  std::vector<std::string> types;

  filter_type filter;
  filter_helper.add_options("used > 80%", "used > 90%", "", filter.get_filter_syntax(), "ignored");
  filter_helper.add_short_threshold("free", modern_filter::shorthand::below, modern_filter::shorthand::unit_percent, "20", "10");
  filter_helper.add_syntax("${status}: ${list}", "${type} = ${used}", "${type}", "", "");
  filter_helper.add_warmup_option();
  filter_helper.get_desc().add_options()("type", po::value<std::vector<std::string> >(&types),
                                         "The type of memory to check: physical (RAM, with the page cache counted as used), cached (RAM, with Buffers "
                                         "and Cached counted as free), available (RAM, with what the kernel can hand out without swapping counted "
                                         "as free: Linux MemAvailable) or swap. Default: physical, cached and swap.");

  if (!filter_helper.parse_options()) return;

  if (types.empty()) {
    types.emplace_back("physical");
    types.emplace_back("cached");
    types.emplace_back("swap");
  }

  if (!filter_helper.build_filter(filter)) return;

  // Check if collector is available and has data
  if (!collector) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Memory collector not initialized");
  }

  if (filter_helper.answer_unless_sampled(collector->memory_status(), "memory")) return;

  const memory_info mem_data = collector->get_memory(1);

  // Build filter objects from collected data
  std::map<std::string, check_mem_filter::filter_obj> mem_map;
  mem_map.emplace("physical", check_mem_filter::filter_obj("physical", mem_data.physical.free, mem_data.physical.total));
  mem_map.emplace("cached", check_mem_filter::filter_obj("cached", mem_data.cached.free, mem_data.cached.total));
  mem_map.emplace("available", check_mem_filter::filter_obj("available", mem_data.available.free, mem_data.available.total));
  mem_map.emplace("swap", check_mem_filter::filter_obj("swap", mem_data.swap.free, mem_data.swap.total));

  for (const std::string &type : types) {
    auto it = mem_map.find(type);
    if (it != mem_map.end()) {
      const std::shared_ptr<check_mem_filter::filter_obj> record(new check_mem_filter::filter_obj(it->second));
      filter.match(record);
    } else {
      return nscapi::protobuf::functions::set_response_bad(*response, "Invalid type: " + type);
    }
  }

  filter_helper.post_process(filter);
}

}  // namespace check_memory
