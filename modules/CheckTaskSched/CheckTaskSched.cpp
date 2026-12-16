// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckTaskSched.h"

#include <boost/program_options.hpp>
#include <map>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <str/utils.hpp>
#include <vector>

#include "TaskSched.h"
#include "filter.hpp"
#include "task_facts.hpp"

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;

bool CheckTaskSched::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias(alias, "task schedule");
  bool enabled = false;
  settings.alias().add_key_to_settings("facts").add_bool(
      task_facts::id_scheduled, sh::bool_key(&enabled, false), "SCHEDULED TASK FACTS",
      "Collect tasks.scheduled: every local task, including disabled and hidden tasks in subfolders. Records contain the full path "
      "(the check's uri), name, folder, enabled and hidden flags. No actions, arguments, accounts or run results. Collected every "
      "facts round except startup; failures retain the previous inventory. Limited to 2500 records with a truncation error.");
  settings.register_all();
  settings.notify();
  facts_scheduled_.store(enabled);
  return true;
}
bool CheckTaskSched::unloadModule() { return true; }

void CheckTaskSched::fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response) {
  if (!facts_scheduled_.load()) return;
  if (request.reason() == "startup") {
    response.error(task_facts::set_tasks, "Not collected during startup: scheduled tasks are read on the first scheduled round, or now with a manual refresh");
    return;
  }
  try {
    task_facts::publish(task_facts::gather(), std::time(nullptr), response);
  } catch (const std::exception &e) {
    response.error(task_facts::set_tasks, std::string("Failed to enumerate scheduled tasks: ") + e.what());
  }
}

void CheckTaskSched::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() == "host.tasks") {
    // The reader behind the tasks.scheduled fact set; what it throws is
    // reported as a failed probe by the generated glue.
    for (const task_facts::task &t : task_facts::gather()) {
      if (t.id.empty()) continue;
      auto record = response.record(t.id);
      record.value("name", t.name).value("folder", t.folder).value("enabled", t.enabled);
      // Not known on the legacy Task Scheduler API.
      if (t.hidden >= 0) record.value("hidden", t.hidden == 1);
    }
  }
}

void log_args(const PB::Commands::QueryRequestMessage::Request &request) {
  std::stringstream ss;
  for (int i = 0; i < request.arguments_size(); i++) {
    if (i > 0) ss << " ";
    ss << request.arguments(i);
  }
  NSC_DEBUG_MSG("Created command: " + ss.str());
}

void CheckTaskSched::CheckTaskSched_(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;

  std::vector<std::string> counters;
  std::string syntax, topSyntax, filter, arg_warn, arg_crit;
  bool debug = false;
  nscapi::program_options::add_help(desc);
  // clang-format off
	desc.add_options()
		("warn", po::value<std::string>(&arg_warn), "Warning bounds.")
		("crit", po::value<std::string>(&arg_crit), "Critical bounds.")
		("MaxWarn", po::value<std::string>(), "Maximum value before a warning is returned.")
		("MaxCrit", po::value<std::string>(), "Maximum value before a critical is returned.")
		("MinWarn", po::value<std::string>(), "Minimum value before a warning is returned.")
		("MinCrit", po::value<std::string>(), "Minimum value before a critical is returned.")
		("Counter", po::value<std::vector<std::string>>(&counters), "The time to check")
		("truncate", po::value<std::string>(), "Deprecated option")
		("syntax", po::value<std::string>(&syntax), "Syntax (same as detail-syntax in the check_tasksched check)")
		("master-syntax", po::value<std::string>(&topSyntax), "Master Syntax (same as top-syntax in the check_tasksched check)")
		("filter", po::value<std::string>(&filter), "Filter (same as filter in the check_tasksched check)")
		("debug", po::value<bool>(&debug)->implicit_value(true)->default_value(false), "Filter (same as filter in the check_tasksched check)")
		;
  // clang-format on

  boost::program_options::variables_map vm;
  std::vector<std::string> extra;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, true, extra)) return;
  std::string warn, crit;

  request.clear_arguments();
  if (vm.count("MaxWarn")) warn = "warn=count > " + vm["MaxWarn"].as<std::string>();
  if (vm.count("MaxCrit")) crit = "crit=count > " + vm["MaxCrit"].as<std::string>();
  if (vm.count("MinWarn")) warn = "warn=count < " + vm["MinWarn"].as<std::string>();
  if (vm.count("MinCrit")) crit = "crit=count > " + vm["MinCrit"].as<std::string>();
  if (!arg_warn.empty()) warn = "warn=count " + arg_warn;
  if (!arg_crit.empty()) crit = "crit=count " + arg_crit;
  if (!warn.empty()) request.add_arguments(warn);
  if (!crit.empty()) request.add_arguments(crit);
  if (debug) request.add_arguments("debug");
  if (!filter.empty()) request.add_arguments("filter=" + filter);
  if (!topSyntax.empty()) {
    boost::replace_all(topSyntax, "%status%", "${task_status}");
    request.add_arguments("top-syntax=" + topSyntax);
  }
  if (!syntax.empty()) {
    boost::replace_all(syntax, "%title%", "${title}");
    boost::replace_all(syntax, "%status%", "${task_status}");
    boost::replace_all(syntax, "%exit_code%", "${exit_code}");
    boost::replace_all(syntax, "%most_recent_run_time%", "${most_recent_run_time}");

    request.add_arguments("detail-syntax=" + syntax);
  }

  log_args(request);
  check_tasksched(request, response);
}

void CheckTaskSched::check_tasksched(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  typedef tasksched_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  std::vector<std::string> file_list;
  std::string files_string;
  std::string computer, user, domain, password, folder;
  bool recursive = true, old = false, hidden = false;

  filter_type filter;
  filter_helper.add_options("exit_code != 0", "exit_code < 0", "enabled = 1", filter.get_filter_syntax(), "warning");
  filter_helper.add_syntax("${status}: ${problem_list}", "${folder}/${title}: ${exit_code} != 0", "${title}", "%(status): No tasks found",
                           "%(status): All tasks are ok");
  // Emit per-task state and missed-run counters as perfdata by default.
  // exit_code (lasttaskresult) is already emitted
  // because it drives the default warn/crit thresholds.
  filter_helper.set_default_perf_config("extra(task_status;number_of_missed_runs)");
  // clang-format off
	filter_helper.get_desc().add_options()
		("force-old", po::value<bool>(&old)->implicit_value(true)->default_value(false), "The name of the computer that you want to connect to.")
		("computer", po::value<std::string>(&computer), "The name of the computer that you want to connect to.")
		("user", po::value<std::string>(&user), "The user name that is used during the connection to the computer.")
		("domain", po::value<std::string>(&domain), "The domain of the user specified in the user parameter.")
		("password", po::value<std::string>(&password), "The password that is used to connect to the computer. If the user name and password are not specified, then the current token is used.")
		("folder", po::value<std::string>(&folder), "The folder in which the tasks to check reside.")
		("recursive", po::value<bool>(&recursive), "Recurse sub folder (defaults to true).")
		("hidden", po::value<bool>(&hidden), "Look for hidden tasks.")
		;
  // clang-format on

  if (!filter_helper.parse_options()) return;

  if (!filter_helper.build_filter(filter)) return;

  try {
    TaskSched query;
    query.findAll(filter, computer, user, domain, password, folder, recursive, hidden, old);
    filter_helper.post_process(filter);
  } catch (const nsclient::nsclient_exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Failed to fetch tasks: " + e.reason());
  }
}
