// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckHelpers.h"

#include "perf_filter.hpp"

#include <algorithm>
#include <boost/program_options.hpp>
#include <boost/thread/thread.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/health.hpp>
#include <nscapi/protobuf/nagios.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <str/utils.hpp>
#include <str/xtos.hpp>
#include <threads/guarded_thread.hpp>
#include <vector>

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;

namespace {
void add_alias(alias::simple_command_map &aliases, const std::string &key, const std::string &arg) {
  try {
    aliases.add(key, arg);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add alias '" + key + "': ", e);
  }
}
}  // namespace

bool CheckHelpers::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "check helpers");

    // Built aside, published once complete: see the member.
    const std::shared_ptr<alias::simple_command_map> aliases = std::make_shared<alias::simple_command_map>(alias::make_simple_command_map());
    aliases->set_path(settings.alias().get_settings_path("alias"));

    // clang-format off
    settings.alias().add_path_to_settings()
      ("alias", sh::fun_values_path([aliases](auto key, auto value) { add_alias(*aliases, key, value); }),
        "Command aliases",
        "A list of aliases for already-defined commands (with arguments).\n"
        "An alias is an internal command that has been predefined to provide a single command without arguments. "
        "Be careful so you don't create loops (e.g. check_loop=check_a, check_a=check_loop).\n"
        "Aliases are also available in CheckExternalScripts under [/settings/external scripts/alias]; "
        "use this section when you want aliases without enabling external-script execution. "
        "If the same alias name is registered by both modules, the last one to load wins - avoid duplicating definitions.",
        "ALIAS", "Query alias")
      ;
    // clang-format on

    settings.register_all();
    settings.notify();
    settings.clear();

    // Each alias is a flat `name = command line` entry under the section
    // above. No per-alias subdirectory, no built-in seed aliases - this
    // section is admin-driven so an operator who wants to migrate from
    // CheckExternalScripts has to copy definitions over by hand, keeping
    // the two modules' alias sets independent.
    nscapi::core_helper core(get_core(), get_id());
    // The whole command line, arguments included: it is what `desc <alias>`
    // at the prompt shows as the command the alias runs.
    std::set<std::string> registered;
    aliases->for_each([&core, &registered](const std::string &name, const alias::simple_command &def) {
      const std::string arguments = def.get_argument();
      core.register_alias(name, "Alias for: " + def.command + (arguments.empty() ? "" : " " + arguments));
      registered.insert(name);
    });
    // An alias dropped from the ini is dropped from the core too, or it kept
    // resolving - to a definition that no longer existed - until a restart.
    for (const std::string &name : registered_aliases_) {
      if (registered.count(name) == 0) core.unregister_alias(name);
    }
    registered_aliases_.swap(registered);
    std::atomic_store(&aliases_, std::shared_ptr<const alias::simple_command_map>(aliases));
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading CheckHelpers", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading CheckHelpers");
    return false;
  }
  return true;
}

bool CheckHelpers::unloadModule() {
  std::list<std::shared_ptr<boost::thread>> workers;
  {
    boost::lock_guard<boost::mutex> lock(workers_mutex_);
    workers.swap(orphaned_workers_);
  }
  for (const std::shared_ptr<boost::thread> &worker : workers) {
    if (!worker->timed_join(boost::posix_time::seconds(1))) worker->detach();
  }
  return true;
}

void CheckHelpers::park_worker(std::shared_ptr<boost::thread> worker) {
  boost::lock_guard<boost::mutex> lock(workers_mutex_);
  // Drop the ones that have finished since they were parked.
  for (auto it = orphaned_workers_.begin(); it != orphaned_workers_.end();) {
    if ((*it)->timed_join(boost::posix_time::seconds(0))) {
      it = orphaned_workers_.erase(it);
    } else {
      ++it;
    }
  }
  orphaned_workers_.push_back(std::move(worker));
}


CheckHelpers::forwarded_identity CheckHelpers::extract_identity(const PB::Commands::QueryRequestMessage &request_message) {
  // Pull the upstream caller identity off the header metadata stamped by
  // core_helper. plugin_manager extracts the same two keys via
  // extract_subject_from_header(); we read them here so we can forward
  // them on the wrapped command's outgoing request.
  forwarded_identity id;
  for (const auto &kv : request_message.header().metadata()) {
    if (kv.key() == "nscp.caller_plugin_id")
      id.caller_plugin_id = kv.value();
    else if (kv.key() == "nscp.principal")
      id.principal = kv.value();
  }
  return id;
}

void CheckHelpers::query_fallback(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                  const PB::Commands::QueryRequestMessage &request_message) {
  const std::shared_ptr<const alias::simple_command_map> aliases = std::atomic_load(&aliases_);
  const boost::optional<alias::simple_command> alias_def = aliases ? aliases->find(request.command()) : boost::none;
  if (!alias_def) {
    nscapi::protobuf::functions::set_response_bad(*response, "No alias found matching: " + request.command());
    return;
  }
  std::list<std::string> args;
  for (int i = 0; i < request.arguments_size(); ++i) args.push_back(request.arguments(i));
  handle_alias(alias_def.value(), args, response, extract_identity(request_message));
}

void CheckHelpers::handle_alias(const alias::simple_command &cd, const std::list<std::string> &src_args, PB::Commands::QueryResponseMessage::Response *response,
                                const forwarded_identity &id) const {
  // $ARGn$ / %ARGn% substitution into the alias's pre-declared argument list.
  // We DO NOT accept or splice in extra arguments that the alias's template
  // didn't already mention - this is the security property that makes
  // aliases safer than CheckExternalScripts' `allow arguments = true` path:
  // the command and arguments are both controlled by the local admin's
  // configuration, not by the remote caller.
  std::list<std::string> args = cd.arguments;
  for (std::string &arg : args) {
    int i = 1;
    for (const std::string &str : src_args) {
      str::utils::replace(arg, "$ARG" + str::xtos(i) + "$", str);
      str::utils::replace(arg, "%ARG" + str::xtos(i) + "%", str);
      i++;
    }
  }

  std::string buffer;
  nscapi::core_helper ch(get_core(), get_id());
  // Forward the upstream caller's identity so the wrapped command's
  // permission check sees the ORIGINAL caller rather than CheckHelpers.
  // When id is empty (legacy call site without metadata), this falls
  // back to stamping CheckHelpers' own plugin_id - same behaviour as
  // plain simple_query.
  if (!ch.simple_query_on_behalf_of(id.caller_plugin_id, id.principal, cd.command, args, buffer)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute: " + cd.get_alias());
    return;
  }
  PB::Commands::QueryResponseMessage tmp;
  tmp.ParseFromString(buffer);
  if (tmp.payload_size() != 1) {
    nscapi::protobuf::functions::set_response_bad(*response, "Invalid response from command: " + cd.get_alias());
    return;
  }
  response->CopyFrom(tmp.payload(0));
}

void check_simple_status(PB::Common::ResultCode status, const PB::Commands::QueryRequestMessage::Request &request,
                         PB::Commands::QueryResponseMessage::Response *response) {
  po::options_description desc = nscapi::program_options::create_desc(request);
  std::string msg;
  desc.add_options()("message", po::value<std::string>(&msg)->default_value("No message"), "Message to return");
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  response->set_result(status);
  response->add_lines()->set_message(msg);
}

void escalate_result(PB::Commands::QueryResponseMessage::Response *response, PB::Common::ResultCode new_result) {
  const PB::Common::ResultCode current = response->result();
  if (current == new_result)
    return;
  else if (current == PB::Common::ResultCode::OK && new_result != PB::Common::ResultCode::OK)
    response->set_result(new_result);
  else if (new_result == PB::Common::ResultCode::OK)
    return;
  else if (current == PB::Common::ResultCode::WARNING && new_result != PB::Common::ResultCode::WARNING)
    response->set_result(new_result);
  else if (new_result == PB::Common::ResultCode::WARNING)
    return;
  else if (current == PB::Common::ResultCode::CRITICAL && new_result != PB::Common::ResultCode::CRITICAL)
    response->set_result(new_result);
  else if (new_result == PB::Common::ResultCode::CRITICAL)
    return;
  else if (current == PB::Common::ResultCode::UNKNOWN && new_result != PB::Common::ResultCode::UNKNOWN)
    response->set_result(new_result);
}

void CheckHelpers::check_critical(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_simple_status(PB::Common::ResultCode::CRITICAL, request, response);
}
void CheckHelpers::check_warning(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_simple_status(PB::Common::ResultCode::WARNING, request, response);
}
void CheckHelpers::check_ok(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_simple_status(PB::Common::ResultCode::OK, request, response);
}
void CheckHelpers::check_version(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  po::options_description desc = nscapi::program_options::create_desc(request);
  std::string msg;
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  nscapi::protobuf::functions::set_response_good(*response, utf8::cvt<std::string>(get_core()->getApplicationVersionString()));
}

bool CheckHelpers::simple_query(const std::string &command, const std::vector<std::string> &arguments, PB::Commands::QueryResponseMessage::Response *response,
                                const forwarded_identity &id) {
  std::string local_response_buffer;
  nscapi::core_helper ch(get_core(), get_id());
  // Convert vector to list - simple_query_on_behalf_of takes only the
  // list overload. The conversion is on the slow path (one wrapped
  // command per request) so the copy doesn't matter.
  std::list<std::string> args_list(arguments.begin(), arguments.end());
  if (!ch.simple_query_on_behalf_of(id.caller_plugin_id, id.principal, command, args_list, local_response_buffer)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute: " + command);
    return false;
  }
  PB::Commands::QueryResponseMessage local_response;
  local_response.ParseFromString(local_response_buffer);
  if (local_response.payload_size() != 1) {
    nscapi::protobuf::functions::set_response_bad(*response, "Invalid payload size: " + command);
    return false;
  }
  response->CopyFrom(local_response.payload(0));
  return true;
}

bool CheckHelpers::simple_query(const std::string &command, const std::list<std::string> &arguments, PB::Commands::QueryResponseMessage::Response *response,
                                const forwarded_identity &id) {
  std::string local_response_buffer;
  nscapi::core_helper ch(get_core(), get_id());
  if (!ch.simple_query_on_behalf_of(id.caller_plugin_id, id.principal, command, arguments, local_response_buffer)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute: " + command);
    return false;
  }
  PB::Commands::QueryResponseMessage local_response;
  local_response.ParseFromString(local_response_buffer);
  if (local_response.payload_size() != 1) {
    nscapi::protobuf::functions::set_response_bad(*response, "Invalid payload size: " + command);
    return false;
  }
  response->CopyFrom(local_response.payload(0));
  return true;
}

void CheckHelpers::check_change_status(PB::Common::ResultCode status, const PB::Commands::QueryRequestMessage::Request &request,
                                       PB::Commands::QueryResponseMessage::Response *response, const forwarded_identity &id) {
  po::options_description desc = nscapi::program_options::create_desc(request);
  po::variables_map vm;
  std::vector<std::string> args;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, true, args)) {
    return;
  }
  if (args.size() == 0) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Needs at least one command");
  }
  std::string command = args.front();
  std::vector<std::string> arguments(args.begin() + 1, args.end());
  PB::Commands::QueryResponseMessage::Response local_response;
  if (!simple_query(command, arguments, &local_response, id)) status = PB::Common::ResultCode::UNKNOWN;
  response->CopyFrom(local_response);
  response->set_result(status);
}
void CheckHelpers::check_always_critical(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                         const PB::Commands::QueryRequestMessage &request_message) {
  check_change_status(PB::Common::ResultCode::CRITICAL, request, response, extract_identity(request_message));
}
void CheckHelpers::check_always_warning(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                        const PB::Commands::QueryRequestMessage &request_message) {
  check_change_status(PB::Common::ResultCode::WARNING, request, response, extract_identity(request_message));
}
void CheckHelpers::check_always_ok(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                   const PB::Commands::QueryRequestMessage &request_message) {
  check_change_status(PB::Common::ResultCode::OK, request, response, extract_identity(request_message));
}
void CheckHelpers::check_negate(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  std::string command;
  std::vector<std::string> arguments;
  po::options_description desc = nscapi::program_options::create_desc(request);
  // clang-format off
  desc.add_options()
    ("ok,o", po::value<std::string>(), "The state to return instead of OK")
    ("warning,w", po::value<std::string>(), "The state to return instead of WARNING")
    ("critical,c", po::value<std::string>(), "The state to return instead of CRITICAL")
    ("unknown,u", po::value<std::string>(), "The state to return instead of UNKNOWN")

    ("command,q", po::value<std::string>(&command), "Wrapped command to execute")
    ("arguments,a", po::value<std::vector<std::string> >(&arguments), "List of arguments (for wrapped command)")
    ;
  // clang-format on
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  if (command.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
  PB::Commands::QueryResponseMessage::Response local_response;
  if (!simple_query(command, arguments, &local_response, id)) return;
  response->CopyFrom(local_response);
  PB::Common::ResultCode new_o = PB::Common::ResultCode::OK;
  PB::Common::ResultCode new_w = PB::Common::ResultCode::WARNING;
  PB::Common::ResultCode new_c = PB::Common::ResultCode::CRITICAL;
  PB::Common::ResultCode new_u = PB::Common::ResultCode::UNKNOWN;

  if (vm.count("ok")) new_o = nscapi::protobuf::functions::parse_nagios(vm["ok"].as<std::string>());
  if (vm.count("warning")) new_w = nscapi::protobuf::functions::parse_nagios(vm["warning"].as<std::string>());
  if (vm.count("critical")) new_c = nscapi::protobuf::functions::parse_nagios(vm["critical"].as<std::string>());
  if (vm.count("unknown")) new_u = nscapi::protobuf::functions::parse_nagios(vm["unknown"].as<std::string>());
  if (response->result() == PB::Common::ResultCode::OK) response->set_result(new_o);
  if (response->result() == PB::Common::ResultCode::WARNING) response->set_result(new_w);
  if (response->result() == PB::Common::ResultCode::CRITICAL) response->set_result(new_c);
  if (response->result() == PB::Common::ResultCode::UNKNOWN) response->set_result(new_u);
}

void CheckHelpers::check_multi(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                               const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  po::options_description desc = nscapi::program_options::create_desc(request);
  std::vector<std::string> arguments;
  std::string separator;
  std::string prefix;
  std::string suffix;
  // clang-format off
  desc.add_options()
    ("command", po::value<std::vector<std::string> >(&arguments), "Commands to run (can be used multiple times)")
    ("arguments", po::value<std::vector<std::string> >(&arguments), "Deprecated alias for command")
    ("separator", po::value<std::string>(&separator)->default_value(", "), "Separator between messages")
    ("prefix", po::value<std::string>(&prefix), "Message prefix")
    ("suffix", po::value<std::string>(&suffix), "Message suffix")
    ;
  // clang-format on
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  if (arguments.size() == 0) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
  // Fan-out cap. Each wrapped command is a full dispatch back through the core
  // (and, for a nested check_multi, another level of stack), so one request
  // carrying thousands of command= entries is a cheap way to make the agent do
  // unbounded work for a single packet. The core's depth guard stops the
  // recursion going deep; this stops it going wide. Well above any real
  // check_multi, which groups a handful of checks.
  const std::size_t max_commands = 128;
  if (arguments.size() > max_commands) {
    return nscapi::protobuf::functions::set_response_bad(
        *response, "Too many commands (" + str::xtos(arguments.size()) + "): check_multi runs at most " + str::xtos(max_commands) + " commands per call");
  }
  response->set_result(PB::Common::ResultCode::OK);
  for (std::string command_line : arguments) {
    std::list<std::string> args;
    str::utils::parse_command(command_line, args);

    if (args.size() == 0) {
      return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
    }
    std::string command = args.front();
    args.pop_front();
    PB::Commands::QueryResponseMessage::Response local_response;
    if (!simple_query(command, args, &local_response, id))
      return nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute command: " + command);
    bool first = true;
    for (const ::PB::Commands::QueryResponseMessage_Response_Line &line : local_response.lines()) {
      if (first && response->lines_size() > 0) {
        ::PB::Commands::QueryResponseMessage_Response_Line *nLine = response->add_lines();
        nLine->CopyFrom(line);
        nLine->set_message(separator + nLine->message());
        first = false;
      } else {
        response->add_lines()->CopyFrom(line);
      }
    }
    escalate_result(response, local_response.result());
  }
  if (response->lines_size() > 0) {
    if (!prefix.empty()) response->mutable_lines(0)->set_message(prefix + response->lines(0).message());
    if (!suffix.empty()) response->mutable_lines(response->lines_size() - 1)->set_message(response->lines(response->lines_size() - 1).message() + suffix);
  }
}

void CheckHelpers::check_and_forward(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                     const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  po::options_description desc = nscapi::program_options::create_desc(request);
  std::vector<std::string> arguments;
  std::string channel;
  std::string legacy_channel;
  std::string command;
  std::string alias;
  std::string source;
  std::string destination;
  // clang-format off
  desc.add_options()
    ("command", po::value<std::string>(&command), "The command to run before forwarding the result")
    ("arguments", po::value<std::vector<std::string> >(&arguments), "An argument for the wrapped command, repeat for more than one")
    ("channel", po::value<std::string>(&channel),
      "The channel to submit the result on, i.e. which client module sends it (NSCA, NRDP, GRAPHITE, ...). Defaults to NSCA")
    ("target", po::value<std::string>(&legacy_channel), "Legacy synonym for channel (kept for backwards compatibility)")
    ("alias", po::value<std::string>(&alias), "Alias (service description) to report the result as, defaults to the name of the command")
    ("destination", po::value<std::string>(&destination),
      "The target to send the message to (resolved by the client module, defaults to its default target)")
    ("source", po::value<std::string>(&source), "The name of the source system, defaults to the host name of this machine")
    ;
  // clang-format on
  po::variables_map vm;

  // No positional option for `arguments`: declaring one makes the key=value
  // token parser break at the literal token "arguments", and the CLI's
  // `--argument key=value` form (which also passes an undashed key=value pair)
  // then feeds its own tokens to the wrapped command. Arguments are given one
  // per `arguments=` instead.
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  if (command.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
  if (channel.empty()) channel = legacy_channel;
  if (channel.empty()) channel = "NSCA";
  // Name the result after the command unless told otherwise: NSCA falls back to
  // the command name on its own, but the metric based channels (Graphite,
  // Elastic, ...) render ${check_alias} verbatim and would emit an empty
  // segment.
  if (alias.empty()) alias = command;

  std::string local_response;
  nscapi::core_helper ch(get_core(), get_id());
  // Convert vector to list - simple_query_on_behalf_of doesn't take
  // a vector overload and the conversion is cheap on this slow path.
  std::list<std::string> args_list(arguments.begin(), arguments.end());
  // The core counts the wrapped command's result as the check `alias`, here
  // rather than when it is submitted, as it does for a schedule: otherwise the
  // one check would be tracked as this command and as the submission both.
  // What this command answers itself is whether the forwarding worked.
  if (!ch.simple_query_on_behalf_of(id.caller_plugin_id, id.principal, command, args_list, {{nscapi::health::check_name_key, alias}}, local_response)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute: " + command);
    return;
  }

  {
    // A permission denial is answered as a successful query with an UNKNOWN
    // "Permission denied" payload, flagged with this header marker by the core
    // (emit_denied_payload in service/plugins/plugin_manager.cpp). It is not
    // the check's result, so it must not be forwarded: submitting it would
    // clobber the last real result for the alias on the server and let a
    // caller who may run check_and_forward but not the wrapped command still
    // push something to its service.
    PB::Commands::QueryResponseMessage resp_msg;
    resp_msg.ParseFromString(local_response);
    for (const auto &kv : resp_msg.header().metadata()) {
      if (kv.key() == "nscp.query_denied") {
        nscapi::protobuf::functions::set_response_bad(*response, "Permission denied: not allowed to run " + command + ", nothing was submitted");
        return;
      }
    }
  }

  // The channels parse what they get as a SubmitRequestMessage, so the query
  // response has to be converted first: the two messages are NOT wire
  // compatible (the query payload is field 2, the submit payload field 3), so
  // handing the raw query response to submit_message used to deliver a message
  // with no payloads at all - the check ran, the submission "succeeded" and
  // nothing whatsoever reached the monitoring server.
  nscapi::protobuf::functions::make_submit_from_query(local_response, channel, alias, destination, source);
  nscapi::health::name_submission(local_response, alias, true);

  std::string submit_response;
  if (!get_core()->submit_message(channel, local_response, submit_response)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to submit to: " + channel);
    return;
  }
  // A multi-channel submission (channel=NSCA,GRAPHITE) hands back one reply
  // payload per channel; the submission only succeeded if every channel
  // accepted it, so parse all of them rather than just the first.
  std::string error;
  if (!nscapi::protobuf::functions::parse_multi_submit_response(submit_response, error)) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to submit to " + channel + ": " + error);
    return;
  }
  nscapi::protobuf::functions::set_response_good(*response, "Message submitted: " + channel);
}

// How many levels of check_timeout may nest.
//
// The core's dispatch-depth guard is thread-local, and check_timeout hands the
// wrapped command to a NEW thread - which legitimately starts at depth zero,
// because it carries its own stack. So nesting through check_timeout is not
// bounded by that guard at all: it trades stack frames for threads, one per
// level, each with its own stack reservation. This counter closes that, by
// carrying the nesting level across the handoff. Eight is far more than any
// real configuration (a timeout around a timeout is unusual already).
const unsigned int max_timeout_depth = 8;
thread_local unsigned int timeout_depth = 0;

// State shared between check_timeout and its worker thread. Owned through a
// shared_ptr by both, so a worker that overruns the timeout keeps writing
// into live heap memory, never into the caller's returned stack frame.
struct worker_object {
  void proc(nscapi::core_wrapper *core, int plugin_id, const std::string &caller_plugin_id, const std::string &principal, std::string command,
            std::vector<std::string> arguments, unsigned int inherited_depth) {
    // Inherit the caller's nesting level: this thread is a continuation of the
    // caller's request, not a fresh one.
    timeout_depth = inherited_depth;
    nscapi::core_helper ch(core, plugin_id);
    // Forward the upstream caller's identity so the wrapped command's
    // permission check sees the original caller rather than CheckHelpers.
    std::list<std::string> args_list(arguments.begin(), arguments.end());
    // This thread is one the core has not seen before, so it is told that the
    // query is part of check_timeout and not a check of its own.
    ok = ch.simple_query_on_behalf_of(caller_plugin_id, principal, command, args_list, {{nscapi::health::nested_key, "1"}}, response_buffer);
  }
  bool ok = false;
  std::string response_buffer;
};

void CheckHelpers::check_timeout(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                 const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  std::string command;
  std::vector<std::string> arguments;
  unsigned long timeout = 30;
  po::options_description desc = nscapi::program_options::create_desc(request);
  // clang-format off
  desc.add_options()
    ("timeout,t", po::value<unsigned long>(&timeout), "The timeout value")
    ("command,q", po::value<std::string>(&command), "Wrapped command to execute")
    ("arguments,a", po::value<std::vector<std::string> >(&arguments), "List of arguments (for wrapped command)")
    ("return,r", po::value<std::string>(), "The return status")
    ;
  // clang-format on
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  if (command.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);

  if (timeout_depth >= max_timeout_depth) {
    return nscapi::protobuf::functions::set_response_bad(
        *response, "check_timeout nested too deep (limit " + str::xtos(max_timeout_depth) +
                       "): each level runs the wrapped command on a new thread, so an unbounded nesting is a thread per level");
  }
  const unsigned int child_depth = timeout_depth + 1;

  // Capture values only: the worker may outlive this call and the module.
  auto obj = std::make_shared<worker_object>();
  nscapi::core_wrapper *core = get_core();
  const int plugin_id = get_id();
  const std::string caller = id.caller_plugin_id;
  const std::string principal = id.principal;
  auto t = threads::start_guarded_thread(
      "check_timeout " + command,
      [obj, core, plugin_id, caller, principal, command, arguments, child_depth]() {
        obj->proc(core, plugin_id, caller, principal, command, arguments, child_depth);
      },
      NSC_THREAD_REPORTER);

  if (t->timed_join(boost::posix_time::seconds(timeout))) {
    if (!obj->ok) {
      return nscapi::protobuf::functions::set_response_bad(*response, "Failed to execute: " + command);
    }
    PB::Commands::QueryResponseMessage local_response;
    local_response.ParseFromString(obj->response_buffer);
    if (local_response.payload_size() != 1) {
      return nscapi::protobuf::functions::set_response_bad(*response, "Invalid payload size: " + command);
    }
    response->CopyFrom(local_response.payload(0));
    if (vm.count("return")) response->set_result(nscapi::protobuf::functions::parse_nagios(vm["return"].as<std::string>()));
  } else {
    park_worker(t);
    nscapi::protobuf::functions::set_response_bad(*response, "Thread failed to return within given timeout");
  }
}

void CheckHelpers::filter_perf(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                               const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  std::string command, sort;
  std::size_t limit;
  std::vector<std::string> arguments;
  po::options_description desc = nscapi::program_options::create_desc(request);
  // clang-format off
  desc.add_options()
    ("sort", po::value<std::string>(&sort)->default_value("none"), "The sort order to use: none, normal or reversed")
    ("limit", po::value<std::size_t>(&limit)->default_value(0), "The maximum number of items to return (0 returns all items)")
    ("command", po::value<std::string>(&command), "Wrapped command to execute")
    ("arguments", po::value<std::vector<std::string> >(&arguments), "List of arguments (for wrapped command)")
    ;
  // clang-format on

  po::positional_options_description p;
  p.add("arguments", -1);
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, p)) return;
  if (command.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
  simple_query(command, arguments, response, id);
  std::vector<PB::Common::PerformanceData> perfs;

  std::stringstream ss;
  for (const ::PB::Commands::QueryResponseMessage_Response_Line &line : response->lines()) {
    ss << line.message() << "\n";
    for (const PB::Common::PerformanceData &perf : line.perf()) {
      perfs.push_back(perf);
    }
  }

  if (sort == "normal")
    std::sort(perfs.begin(), perfs.end(), perf_filter::normal_sort());
  else if (sort == "reverse")
    std::sort(perfs.begin(), perfs.end(), perf_filter::reverse_sort());
  response->clear_lines();
  ::PB::Commands::QueryResponseMessage_Response_Line *line = response->add_lines();
  line->set_message(ss.str());
  if (limit > 0 && perfs.size() > limit) perfs.erase(perfs.begin() + limit, perfs.end());
  for (const PB::Common::PerformanceData &v : perfs) {
    line->add_perf()->CopyFrom(v);
  }
}

void CheckHelpers::render_perf(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                               const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  modern_filter::data_container data;
  modern_filter::cli_helper<perf_filter::filter> filter_helper(request, response, data);

  std::string command;
  std::vector<std::string> arguments;
  bool remove_perf = false;
  po::options_description desc = nscapi::program_options::create_desc(request);
  perf_filter::filter filter;
  filter_helper.add_options("", "", "", filter.get_filter_syntax(), "unknown");
  filter_helper.disable_short_thresholds();
  filter_helper.add_syntax("%(status): %(message) %(list)", "%(key)\t%(value)\t%(unit)\t%(warn)\t%(crit)\t%(min)\t%(max)\n", "%(key)", "", "");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("command", po::value<std::string>(&command), "Wrapped command to execute")
    ("arguments", po::value<std::vector<std::string> >(&arguments), "List of arguments (for wrapped command)")
    ("remove-perf", po::value<bool>(&remove_perf)->implicit_value(true)->default_value(false), "List of arguments (for wrapped command)")
    ;
  // clang-format on

  po::positional_options_description p;
  p.add("arguments", -1);

  if (!filter_helper.parse_options(p)) return;

  if (!filter_helper.build_filter(filter)) return;

  if (command.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
  simple_query(command, arguments, response, id);
  for (int i = 0; i < response->lines_size(); i++) {
    ::PB::Commands::QueryResponseMessage_Response_Line *line = response->mutable_lines(i);
    for (const PB::Common::PerformanceData &perf : line->perf()) {
      std::shared_ptr<perf_filter::filter_obj> record(new perf_filter::filter_obj(perf));
      filter.match(record);
    }
    if (remove_perf) line->clear_perf();
  }
  filter_helper.post_process(filter);
}

void CheckHelpers::xform_perf(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                              const PB::Commands::QueryRequestMessage &request_message) {
  const forwarded_identity id = extract_identity(request_message);
  modern_filter::data_container data;

  std::string command, mode, field, replace;
  std::vector<std::string> arguments;
  po::options_description desc = nscapi::program_options::create_desc(request);
  // clang-format off
  desc.add_options()
    ("command", po::value<std::string>(&command), "Wrapped command to execute")
    ("arguments", po::value<std::vector<std::string> >(&arguments), "List of arguments (for wrapped command)")
    ("mode", po::value<std::string>(&mode), "Transformation mode: extract to fetch data or minmax to add missing min/max")
    ("field", po::value<std::string>(&field), "Field to work with (value, warn, crit, max, min)")
    ("replace", po::value<std::string>(&replace), "Replace expression for the alias")
    ;
  // clang-format on

  po::positional_options_description p;
  p.add("arguments", -1);
  po::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, p)) return;

  if (command.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "Missing command", *response);
  simple_query(command, arguments, response, id);

  if (mode == "extract") {
    std::vector<std::string> repl;
    boost::split(repl, replace, boost::is_any_of("="));
    if (repl.size() != 2) return nscapi::program_options::invalid_syntax(desc, request.command(), "Invalid syntax replace string", *response);

    for (int i = 0; i < response->lines_size(); i++) {
      ::PB::Commands::QueryResponseMessage_Response_Line *line = response->mutable_lines(i);
      std::vector<PB::Common::PerformanceData> perf;
      for (int j = 0; j < line->perf_size(); j++) {
        const PB::Common::PerformanceData &cp = line->perf(j);
        PB::Common::PerformanceData np;
        np.CopyFrom(cp);
        np.set_alias(boost::replace_all_copy(cp.alias(), repl[0], repl[1]));
        if (field == "max") {
          if (cp.has_float_value()) {
            np.mutable_float_value()->set_value(cp.float_value().maximum().value());
            perf.push_back(np);
          }
        } else if (field == "min") {
          if (cp.has_float_value()) {
            np.mutable_float_value()->set_value(cp.float_value().minimum().value());
            perf.push_back(np);
          }
        }
      }
      for (const PB::Common::PerformanceData &p2 : perf) {
        line->add_perf()->CopyFrom(p2);
      }
    }
  } else if (mode == "minmax") {
    for (int i = 0; i < response->lines_size(); i++) {
      ::PB::Commands::QueryResponseMessage_Response_Line *line = response->mutable_lines(i);
      for (int index = 0; index < line->perf_size(); index++) {
        PB::Common::PerformanceData *np = line->mutable_perf(index);
        if (np->has_float_value()) {
          if (np->float_value().unit() == "%") {
            np->mutable_float_value()->mutable_maximum()->set_value(100);
            np->mutable_float_value()->mutable_minimum()->set_value(0);
          }
        }
      }
    }
  } else {
    return nscapi::program_options::invalid_syntax(desc, request.command(), "Invalid mode specified", *response);
  }
}