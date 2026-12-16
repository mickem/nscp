// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "PythonScript.h"

#include <scripts/script_files.hpp>
#include <set>

#include <boost/program_options.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/settings/helper.hpp>
#include <scripts/script_root_setting.hpp>

#include "boost_python_wrapper.hpp"
#include "extscr_cli.h"
#include "python_script.hpp"
#include "script_provider.hpp"
#include "script_wrapper.hpp"

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;
namespace py = boost::python;

bool PythonScript::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  // The alias the module answers to: what it was loaded as, or the default
  // `python` its settings live under when it was loaded without one. Scripts
  // get it as init()'s plugin_alias, which the docs tell them to key their own
  // settings on - an empty one turned /settings/<script>/<plugin_alias>/...
  // into a path with an empty segment.
  alias_ = alias.empty() ? "python" : alias;
  // The names this module answers to in the core, which is the alias it was
  // loaded as - not the `python` stand-in above: a module loaded without an
  // alias is not called `python` there, and another module may be.
  script_wrapper::command_wrapper::register_self(get_id(), "PythonScript", alias);

  if (mode == NSCAPI::reloadStart) {
    nscapi::core_helper ch(get_core(), get_id());
    for (const std::string &s : script_wrapper::functions::get()->get_commands()) {
      ch.unregister_command(s);
    }
    if (provider_) {
      provider_->clear();
    }
  }

  try {
    std::string python_cache;
    std::string python_lib;
    std::string script_root;

    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "python");

    settings.alias()
        .add_key_to_settings()
        .add_string("python cache", sh::string_key(&python_cache), "Python cache", "Override python cache folder.")
#ifdef __linux__
        .add_string("python lib", sh::string_key(&python_lib, DEFAULT_PYTHON_LIB), "Python lib", "The python DLL to load")
#endif
        ;
    // Shared with the other script modules and read from [/settings/default]
    // when this section does not set it: see include/scripts/script_root.hpp.
    scripts::root::register_key(settings, &script_root);

    // clang-format off
    settings.alias().add_path_to_settings()

      ("scripts", sh::fun_values_path([this] (auto key, auto value) { this->loadScript(key, value); }),
	      "Python scripts", "A list of scripts available to run from the PythonScript module.",
	      "SCRIPT", "For more configuration options add a dedicated section")
      ;
    // clang-format on

    // [/settings/python/metrics]: the scripts decide what they publish, so
    // there are no sections to name here - only the level for all of it.
    nscapi::metrics_level::settings_values metrics_levels;
    settings.alias().add_key_to_settings("metrics").add_string(
        "default", sh::string_key(&metrics_levels.default_value, "full"), nscapi::metrics_level::default_key_title(),
        nscapi::metrics_level::whole_key_description(
            "Applies to every metric the loaded scripts return from their fetch_metrics callbacks, together. A script can label a metric "
            "(the `labels` of the dict form); summary keeps the metrics that carry no label and those whose every label value is `total` "
            "or `_Total`, and drops every other labelled one. A script that labels nothing publishes the same at summary as at full, and "
            "one that wants a total kept at summary publishes it labelled `total`."));

    // The `scripts` callback only records what it finds; notify() below is
    // what runs it, and at that point there is no Python interpreter yet -
    // constructing a script takes the GIL, and `python_script::init()` cannot
    // run any earlier because the two settings it needs are read by this same
    // walk. Clear the list first so a reload does not load every script twice.
    pending_scripts_.clear();

    settings.register_all();
    settings.notify();

    std::vector<std::string> metrics_errors;
    metrics_levels_.set(nscapi::metrics_level::make_policy(metrics_levels, settings.alias().get_settings_path("metrics"), metrics_errors));
    for (const std::string &e : metrics_errors) NSC_LOG_ERROR(e);

    // The scripts folder (`script root`, ${scripts} by default). Known only
    // now that the key has been read, which is why the provider is told
    // rather than built with it.
    const boost::filesystem::path root =
        scripts::root::resolve_or_default(
            script_root, [this](const std::string &value) { return get_core()->expand_path(value); }, [](const std::string &why) { NSC_LOG_ERROR_STD(why); })
            .scripts;
    NSC_DEBUG_MSG_STD("Python scripts folder: " + (root / "python").string());

    // Construct once: a reload would otherwise replace the provider under
    // the query threads that hold it.
    if (!provider_)
      provider_ = std::make_shared<script_provider>(get_id(), get_core(), root);
    else
      provider_->set_scripts_folder(root);

    python_script::init(python_cache, python_lib);

    // Now that the interpreter exists, the recorded scripts can be loaded.
    load_pending_scripts();

  } catch (...) {
    NSC_LOG_ERROR_STD("Exception caught: <UNKNOWN EXCEPTION>");
    return false;
  }
  return true;
}

void PythonScript::loadScript(std::string alias, std::string file) { pending_scripts_.emplace_back(alias, file); }

void PythonScript::load_pending_scripts() {
  for (const std::pair<std::string, std::string> &script : pending_scripts_) {
    if (!provider_) {
      NSC_LOG_ERROR_STD("Could not find script: no provider " + script.second);
    } else {
      provider_->add_command(script.first, script.second, alias_);
    }
  }
  pending_scripts_.clear();
}

namespace {
// The listing as records: the path below the root as the id, the spelling a
// setting takes, and the file name.
void describe_scripts(const std::list<scripts::files::listed_script> &listed, nscapi::discovery::response &response) {
  for (const scripts::files::listed_script &s : listed) response.record(s.id).value("script", s.script).value("name", s.name);
}
}  // namespace

void PythonScript::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() != "scripts.python") return;
  // ${scripts}/python as `py list` walks it, spelled relative to ${scripts}.
  if (!provider_) return response.failed("Python scripts are not loaded");
  const boost::filesystem::path root = provider_->get_root();
  describe_scripts(scripts::files::list_for_discovery(root, root.parent_path()), response);
}

bool PythonScript::unloadModule() {
  if (provider_) {
    provider_->clear();
  }
  python_script::destroy();
  return true;
}

bool PythonScript::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage::Request &request,
                                   PB::Commands::ExecuteResponseMessage::Response *response, const PB::Commands::ExecuteRequestMessage &request_message) {
  std::string command = request.command();
  if (command == "ext-scr" && request.arguments_size() > 0)
    command = request.arguments(0);
  else if (command.empty() && target_mode == NSCAPI::target_module && request.arguments_size() > 0)
    command = request.arguments(0);
  else if (command.empty() && target_mode == NSCAPI::target_module)
    command = "help";
  try {
    if (command == "help") {
      nscapi::protobuf::functions::set_response_bad(*response, "Usage: nscp py [add|execute|list|install|delete] --help");
      return true;
    } else if (command == "execute" || command == "python-script") {
      execute_script(request, response);
      return true;
    }
    extscr_cli client(provider_, alias_);
    if (client.run(command, request, response)) {
      return true;
    }
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    nscapi::protobuf::functions::set_response_bad(*response, "Error: ");
  }

  std::shared_ptr<script_wrapper::function_wrapper> inst = script_wrapper::function_wrapper::create(get_id());
  if (inst->has_cmdline(request.command())) {
    std::string buffer;
    inst->handle_exec(request.command(), request_message.SerializeAsString(), buffer);
    PB::Commands::ExecuteResponseMessage local_response;
    local_response.ParseFromString(buffer);
    if (local_response.payload_size() != 1) {
      nscapi::protobuf::functions::set_response_bad(*response, "Invalid response: " + request.command());
      return true;
    }
    response->CopyFrom(local_response.payload(0));
  }
  if (inst->has_simple_cmdline(request.command())) {
    std::list<std::string> args;
    for (int i = 0; i < request.arguments_size(); i++) args.push_back(request.arguments(i));
    std::string result;
    NSCAPI::nagiosReturn ret = inst->handle_simple_exec(request.command(), args, result);
    response->set_message(result);
    response->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(ret));
    return true;
  }
  return false;
}

void PythonScript::execute_script(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::options_description desc = nscapi::program_options::create_desc(request);
  po::variables_map vm;
  nscapi::program_options::unrecognized_map script_options;
  std::string file;
  // clang-format off
	desc.add_options()
		("help", "Show help.")
		("script", po::value<std::string>(&file), "The script to run")
		("file", po::value<std::string>(&file), "The script to run")
		;
  // clang-format on

  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);

    po::parsed_options parsed = cmd.allow_unregistered().run();
    po::store(parsed, vm);
    po::notify(vm);
    script_options = po::collect_unrecognized(parsed.options, po::include_positional);
    if (!script_options.empty() && (script_options[0] == "execute" || script_options[0] == "exec" || script_options[0] == "python-script"))
      script_options.erase(script_options.begin());

  } catch (...) {
    return nscapi::program_options::report_command_exception(desc, request.command(), *response);
  }

  if (vm.count("help")) {
    nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
    return;
  }

  boost::optional<boost::filesystem::path> ofile = provider_->find_file(file);
  if (!ofile) {
    nscapi::protobuf::functions::set_response_bad(*response, "Script not found: " + file);
    return;
  }
  std::string script_file = ofile.value().string();
  python_script script(get_id(), provider_->scripts_folder().string(), "", "", script_file);
  std::list<std::string> ops(script_options.begin(), script_options.end());
  if (!script.callFunction("__main__", ops)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute __main__");
    return;
  }
  nscapi::protobuf::functions::set_response_good(*response, "");
}

void PythonScript::query_fallback(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                  const PB::Commands::QueryRequestMessage &request_message) {
  std::shared_ptr<script_wrapper::function_wrapper> inst = script_wrapper::function_wrapper::create(get_id());
  // The core asks a command for its parameters by running it with the single
  // argument `help-pb` (behind /api/v2/queries/<name>/help). A
  // simple_function handler has none to declare and cannot tell that request
  // from a real one, so handing it over ran the check - side effects and all -
  // only to have its answer discarded. Answer it here: no parameters. A raw
  // Registry.function handler sees the whole request and can answer it itself.
  if (request.arguments_size() == 1 && request.arguments(0) == "help-pb" && !inst->has_function(request.command()) && inst->has_simple(request.command())) {
    response->set_command(request.command());
    response->set_result(PB::Common::ResultCode::OK);
    return;
  }
  if (inst->has_function(request.command())) {
    std::string buffer;
    if (inst->handle_query(request.command(), request_message.SerializeAsString(), buffer) != NSCAPI::query_return_codes::returnOK) {
      return nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute script " + request.command());
    }
    PB::Commands::QueryResponseMessage local_response;
    local_response.ParseFromString(buffer);
    if (local_response.payload_size() != 1) return nscapi::protobuf::functions::set_response_bad(*response, "Invalid response: " + request.command());
    response->CopyFrom(local_response.payload(0));
  }
  if (inst->has_simple(request.command())) {
    std::list<std::string> args;
    for (int i = 0; i < request.arguments_size(); i++) args.push_back(request.arguments(i));
    std::string msg, perf;
    NSCAPI::nagiosReturn ret = inst->handle_simple_query(request.command(), args, msg, perf);
    ::PB::Commands::QueryResponseMessage_Response_Line *line = response->add_lines();
    nscapi::protobuf::functions::parse_performance_data(line, perf);
    line->set_message(msg);
    response->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(ret));
  }
}

void PythonScript::handleNotification(const std::string &channel, const PB::Commands::QueryResponseMessage::Response &request,
                                      PB::Commands::SubmitResponseMessage::Response *response, const PB::Commands::SubmitRequestMessage &request_message) {
  std::shared_ptr<script_wrapper::function_wrapper> inst = script_wrapper::function_wrapper::create(get_id());
  if (inst->has_message_handler(channel)) {
    std::string buffer;
    if (inst->handle_message(channel, request_message.SerializeAsString(), buffer) == NSCAPI::api_return_codes::isSuccess) {
      PB::Commands::SubmitResponseMessage local_response;
      local_response.ParseFromString(buffer);
      if (local_response.payload_size() == 1) {
        response->CopyFrom(local_response.payload(0));
        return;
      }
    }
  }
  if (inst->has_simple_message_handler(channel)) {
    // A submission names the system it is about in its header (the sender, as
    // check_and_forward's `source` and the passive receivers set it); a result
    // only carries a source of its own when its producer filled one in. Hand
    // the script whichever there is, as the WEB result cache does.
    const std::string source = request.source().empty() ? request_message.header().sender_id() : request.source();
    for (::PB::Commands::QueryResponseMessage_Response_Line line : request.lines()) {
      std::string perf = nscapi::protobuf::functions::build_performance_data(line, nscapi::protobuf::functions::no_truncation);
      if (inst->handle_simple_message(channel, source, request.command(), request.result(), line.message(), perf) !=
          NSCAPI::api_return_codes::isSuccess)
        return nscapi::protobuf::functions::set_response_bad(*response, "Invalid response: " + channel);
    }
    return nscapi::protobuf::functions::set_response_good(*response, "");
  }
  return nscapi::protobuf::functions::set_response_bad(*response, "Unable to process message: " + channel);
}

void PythonScript::onEvent(const PB::Commands::EventMessage &request, const std::string &buffer) {
  std::shared_ptr<script_wrapper::function_wrapper> inst = script_wrapper::function_wrapper::create(get_id());
  if (inst->has_event_handler("$$event$$")) {
    inst->on_event("$$event$$", buffer);
  }
  // Registry.event_pb(name, fn) gets the whole message, so once per event
  // name it carries - not once per line, which handed it the same message
  // once for every record in it. Registry.event gets one record per call.
  std::set<std::string> pb_delivered;
  for (const ::PB::Commands::EventMessage::Request &line : request.payload()) {
    if (line.event() != "$$event$$" && pb_delivered.insert(line.event()).second && inst->has_event_handler(line.event())) {
      inst->on_event(line.event(), buffer);
    }
    if (inst->has_simple_event_handler(line.event())) {
      std::vector<std::pair<std::string, std::string>> data;
      for (const PB::Common::KeyValue &e : line.data()) {
        data.emplace_back(e.key(), e.value());
      }
      inst->on_simple_event(line.event(), data);
    }
  }
}

void PythonScript::submitMetrics(const PB::Metrics::MetricsMessage &response) {
  std::shared_ptr<script_wrapper::function_wrapper> inst = script_wrapper::function_wrapper::create(get_id());
  if (inst->has_submit_metrics()) {
    std::string buffer;
    inst->submit_metrics(response.SerializeAsString());
  }
}
void PythonScript::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  // One copy for the whole round: a reload swapping the policy meanwhile
  // takes effect on the next one. The scripts are called at every level, off
  // included: a callback may keep state between calls (a rate, a counter it
  // samples), and the level only decides what is published.
  const std::shared_ptr<const nscapi::metrics_level::policy> levels = metrics_levels_.get();
  std::shared_ptr<script_wrapper::function_wrapper> inst = script_wrapper::function_wrapper::create(get_id());
  if (inst->has_metrics_fetcher()) {
    std::string buffer;
    PB::Metrics::MetricsMessage::Response r2;
    inst->fetch_metrics(buffer);
    r2.ParseFromString(buffer);
    const int first = response->bundles_size();
    for (const PB::Metrics::MetricsBundle &b : r2.bundles()) response->add_bundles()->CopyFrom(b);
    nscapi::metrics_level::apply_whole(levels->default_level(), response, first);
  }
}
