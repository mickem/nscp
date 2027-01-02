// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckExternalScripts.h"

#include <scripts/script_files.hpp>
#include <config.h>

#include <boost/filesystem.hpp>
#include <boost/regex.hpp>
#include <file_helpers.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <nscapi/protobuf/nagios.hpp>
#include <nscapi/settings/helper.hpp>
#include <process/argv_quote.hpp>
#include <process/execute_process.hpp>
#include <scripts/script_root_setting.hpp>
#include <str/format.hpp>
#include <str/utils.hpp>

#include "extscr_cli.h"
#include "script_provider.hpp"

namespace sh = nscapi::settings_helper;

CheckExternalScripts::CheckExternalScripts() : kill_tree(false) {}
CheckExternalScripts::~CheckExternalScripts() {}

void CheckExternalScripts::addAllScriptsFrom(std::string str_path) {
  std::string pattern = "*.*";
  boost::filesystem::path path(str_path);
  if (!boost::filesystem::is_directory(path)) {
    if (path.has_relative_path()) path = get_base_path() / path;
    if (!boost::filesystem::is_directory(path)) {
      file_helpers::patterns::pattern_type split_path = file_helpers::patterns::split_pattern(path);
      if (!boost::filesystem::is_directory(split_path.first)) {
        NSC_LOG_ERROR_STD("Path was not found: " + split_path.first.string());
        return;
      }
      path = split_path.first;
      pattern = split_path.second.string();
    }
  }
  NSC_DEBUG_MSG("Using script path: " + path.string());
  boost::regex re;
  try {
    std::string pre = file_helpers::patterns::glob_to_regexp(pattern);
    NSC_DEBUG_MSG("Using regexp: " + pre);
    re = pre;
  } catch (std::exception &e) {
    NSC_LOG_ERROR_EXR("Invalid pattern: " + pattern, e);
    return;
  }
  boost::filesystem::directory_iterator end_itr;
  for (boost::filesystem::directory_iterator itr(path); itr != end_itr; ++itr) {
    if (!is_directory(itr->status())) {
      std::string name = file_helpers::meta::get_filename(itr->path());
      std::string cmd = itr->path().string();
      if (allowArgs_) {
        cmd += " %ARGS%";
      }
      if (regex_match(name, re)) add_command(name, cmd);
    }
  }
}

bool CheckExternalScripts::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  // A module loaded again after a shutdown pass runs scripts again. Not on a
  // reload: one can still arrive after prepareShutdown (the servers of other
  // modules take work until they are unloaded), and it must not switch the
  // launches back on for a stop that is under way.
  if (mode != NSCAPI::reloadStart) process::allow_launches();
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "external scripts");

    aliases_.set_path(settings.alias().get_settings_path("alias"));
    std::string wrappings_path = settings.alias().get_settings_path("wrappings");
    std::string scriptRoot;
    std::string scriptDirectory;
    std::map<std::string, std::string> wrappings;

    // clang-format off
    settings.alias().add_path_to_settings()
      ("wrappings", sh::string_map_path(&wrappings)
	      , "Script wrappings", "A list of templates for defining script commands.\nEnter any command line here and they will be expanded by scripts placed under the wrapped scripts section. %SCRIPT% will be replaced by the actual script an %ARGS% will be replaced by any given arguments.",
	      "WRAPPING", "An external script wrapping")
      ("alias", sh::fun_values_path([this] (auto key, auto value) { this->add_alias(key, value); }),
	      "Command aliases", "A list of aliases for already defined commands (with arguments).\n"
	      "An alias is an internal command that has been predefined to provide a single command without arguments. Be careful so you don't create loops (ie check_loop=check_a, check_a=check_loop)",
	      "ALIAS", "Query alias")
      ;
    // clang-format on

    settings.register_all();
    settings.notify();
    settings.clear();

    // Default wrappings. We deliberately invoke the script interpreter
    // directly (not through `cmd /c ... | powershell -command -`) so that
    // attacker-controlled $ARGn$ values do not pass through cmd.exe's parser
    // before reaching PowerShell. The token-level argv build in handle_command
    // turns every $ARGn$ substitution into a single argv element, and the
    // launcher invokes powershell.exe / cscript.exe / the .bat directly with
    // CreateProcess + lpApplicationName.
    if (wrappings.find("ps1") == wrappings.end()) {
      wrappings["ps1"] = "powershell.exe -NoProfile -ExecutionPolicy Bypass -NonInteractive -File \"scripts\\%SCRIPT%\" $ARGS\"$";
      settings.register_key_string(wrappings_path, "ps1", "POWERSHELL WRAPPING", "Command line used for executing wrapped ps1 (powershell) scripts",
                                   "powershell.exe -NoProfile -ExecutionPolicy Bypass -NonInteractive -File \"scripts\\%SCRIPT%\" $ARGS\"$");
      settings.set_static_key(wrappings_path, "ps1", wrappings["ps1"]);
    }
    if (wrappings.find("vbs") == wrappings.end()) {
      wrappings["vbs"] = "cscript.exe //T:30 //NoLogo \"scripts\\lib\\wrapper.vbs\" %SCRIPT% $ARGS\"$";
      settings.register_key_string(wrappings_path, "vbs", "Visual basic script", "Command line used for wrapped vbs scripts",
                                   "cscript.exe //T:30 //NoLogo \"scripts\\lib\\wrapper.vbs\" %SCRIPT% $ARGS\"$");
      settings.set_static_key(wrappings_path, "vbs", wrappings["vbs"]);
    }
    if (wrappings.find("bat") == wrappings.end()) {
      wrappings["bat"] = "\"scripts\\%SCRIPT%\" $ARGS\"$";
      settings.register_key_string(wrappings_path, "bat", "Batch file", "Command used for executing wrapped batch files", "\"scripts\\%SCRIPT%\" $ARGS\"$");
      settings.set_static_key(wrappings_path, "bat", wrappings["bat"]);
    }

    if (aliases_.empty()) {
      NSC_DEBUG_MSG("No aliases found (adding default)");

      add_alias("alias_cpu", "check_cpu");
      add_alias("alias_cpu_ex", "check_cpu \"warn=load > $ARG1$\" \"crit=load > $ARG2$\" time=5m time=1m time=30s");
      add_alias("alias_mem", "check_memory");
      add_alias("alias_top_memory_users",
                "filter_perf sort=normal limit=5 command=check_process arguments \"warn=working_set > 3G\" \"crit=working_set > 4G\" \"detail-syntax=%(exe) "
                "ws=%(working_set)\"");
      add_alias("alias_top_memory_users_ex",
                "filter_perf sort=normal limit=5 command=check_process arguments \"warn=working_set > $ARG1$\" \"crit=working_set > $ARG2$\" "
                "\"detail-syntax=%(exe) ws=%(working_set)\"");
      add_alias("alias_up", "check_uptime");
      add_alias("alias_disk", "check_drivesize");
      add_alias("alias_disk_loose", "check_drivesize");
      add_alias("alias_volumes", "check_drivesize");
      add_alias("alias_volumes_loose", "check_drivesize");
      add_alias("alias_service", "check_service");
      add_alias("alias_service_ex", "check_service \"exclude=Net Driver HPZ12\" \"exclude=Pml Driver HPZ12\" exclude=stisvc");
      add_alias("alias_process", "check_process \"process=$ARG1$\" \"crit=state != 'started'\"");
      add_alias("alias_process_stopped", "check_process \"process=$ARG1$\" \"crit=state != 'stopped'\"");
      add_alias("alias_process_count", "check_process \"process=$ARG1$\" \"warn=count > $ARG2$\" \"crit=count > $ARG3$\"");
      add_alias("alias_process_hung", "check_process \"filter=is_hung\" \"crit=count>0\"");
      add_alias("alias_event_log", "check_eventlog");
      add_alias("alias_file_size",
                "check_files \"path=$ARG1$\" \"crit=size > $ARG2$\" \"top-syntax=${list}\" \"detail-syntax=${filename] ${size}\" max-dir-depth=10");
      add_alias("alias_file_age",
                "check_files \"path=$ARG1$\" \"crit=written > $ARG2$\" \"top-syntax=${list}\" \"detail-syntax=${filename] ${written}\" max-dir-depth=10");
      add_alias("alias_sched_all", "check_tasksched show-all \"syntax=${title}: ${exit_code}\" \"crit=exit_code ne 0\"");
      add_alias("alias_sched_long",
                "check_tasksched \"filter=status = 'running'\" \"detail-syntax=${title} (${most_recent_run_time})\" \"crit=most_recent_run_time < -$ARG1$\"");
      add_alias("alias_sched_task", "check_tasksched show-all \"filter=title eq '$ARG1$'\" \"detail-syntax=${title} (${exit_code})\" \"crit=exit_code ne 0\"");
      //			add_alias("alias_updates", "check_updates -warning 0 -critical 0");
    }

    settings.alias()
        .add_key_to_settings()
        .add_int("timeout", sh::uint_key(&timeout, 60), "Command timeout",
                 "The maximum time in seconds that a command can execute. (if more then this execution will be aborted). NOTICE this only affects external "
                 "commands not internal ones.")
        .add_bool("kill tree", sh::bool_key(&kill_tree, false), "Kill process tree",
                  "Kill all child processes (notice this might accidentally kill other processes if PIDs are reused when killing the process). On Linux the "
                  "script then runs in a session of its own, and the whole process group is signalled when it times out or the module unloads, so helpers "
                  "it backgrounds die with it; a script that calls setsid() itself gets EPERM, as it already leads its session. On Windows the script then "
                  "runs in a job object, so a timeout or a module unload ends it and every process it started; a process the script starts with "
                  "CREATE_BREAKAWAY_FROM_JOB is refused. Before Windows 8 (Server 2012) there is no job, so a timeout then ends the children it can still find "
                  "and a module unload ends the script only.")

        .add_bool("allow arguments", sh::bool_key(&allowArgs_, false), "Allow arguments when executing external scripts",
                  "This option determines whether or not we will allow clients to specify arguments to commands that are executed. NOTICE this governs "
                  "external script commands only. Command aliases (the alias section) always substitute their client arguments into the internal command they "
                  "wrap regardless of this setting, because they dispatch to another internal check rather than spawning a process - the wrapped check's own "
                  "argument handling applies. Restrict which commands an alias may reach through the query permissions, not this flag.")

        .add_bool("allow nasty characters", sh::bool_key(&allowNasty_, false), "Allow certain potentially dangerous characters in arguments",
                  "This option determines whether or not the we will allow clients to specify nasty (as in |`&><'\"\\[]{}) characters in arguments.")

        .add_file("script path", sh::string_key(&scriptDirectory), "Load all scripts in a given folder",
                  "Load all scripts in a given directory and use them as commands. SECURITY: every file in this directory becomes a runnable command (with "
                  "%ARGS% appended when arguments are allowed), so write/create access to the directory is equivalent to command execution as the service "
                  "account - restrict it with filesystem ACLs. Prefer listing individual scripts explicitly under the scripts section over pointing this at a "
                  "shared or writable folder.");

    // Shared with PythonScript and LUAScript, and read from [/settings/default]
    // when the module's own section does not set it, so one line in a fleet
    // bundle moves every script module to the tree the bundle shipped.
    scripts::root::register_key(settings, &scriptRoot,
                                " It is also what ext-scr show/delete are confined to and where ext-scr add --import copies to; ext-scr add --script "
                                "<path> is not bounded by it (an administrator-only action, equivalent to editing the configuration directly).");

    settings.register_all();
    settings.notify();
    settings.clear();

    scripts::root::layout layout = scripts::root::resolve_or_default(
        scriptRoot, [this](const std::string &value) { return get_core()->expand_path(value); }, [](const std::string &why) { NSC_LOG_ERROR_STD(why); });
#ifdef WIN32
    // The built-in layout keeps the installation directory as the launch
    // directory even when a [paths] override has moved ${scripts} elsewhere:
    // every `scripts\x.bat` entry on such a host was written against the
    // installation directory, where the shipped scripts folder still is, and
    // the launcher always started scripts there. A configured root is a
    // statement about the whole tree and takes its parent.
    if (!layout.configured) layout.base = get_base_path();
#endif
    // Where a relative command is rooted and where the script runs: the folder
    // above the scripts folder. On Windows that is what it always was for the
    // default layout; on Unix the shipped unit set the same directory and a
    // hand-started agent inherited whatever it had, so setting it here makes
    // the two agree. A folder that is not there would fail every script out
    // loud (the launcher refuses a working directory it cannot enter), so a
    // missing one is reported once and the script inherits the service's
    // directory instead - a command written with an absolute path keeps
    // working, and a relative one could not have resolved anyway.
    //
    // Decided here, before the provider is built from the layout, so that
    // what `ext-scr add --import` records a script relative to is the folder
    // the launcher really roots at: with the fallback applied only to the
    // launcher, an import under `script root = fleet` written before the
    // first sync created the fleet tree, recorded `scripts/<name>` against
    // it, and registered a command that could not resolve until the next
    // reload re-read the root.
    //
    // A bare relative name, or a scripts folder at a root directory, has no
    // folder above it; the installation directory is the one place that
    // always exists.
    if (layout.base.empty()) layout.base = get_base_path();
    auto site = std::make_shared<launch_site>();
    boost::system::error_code base_error;
    if (boost::filesystem::is_directory(layout.base, base_error)) {
      site->root = layout.base.string();
      site->working_directory = site->root;
    } else {
      // Not there, or not readable past some component: either way the
      // message is the point, not an exception that fails the module load.
      // Both go back to what they were before the key existed - the
      // installation directory as the rooting base, and no working directory
      // of the agent's choosing. On Windows the launcher runs the child in
      // the rooting base when no working directory is set, so that base has
      // to be a folder that exists, or every script fails, absolute commands
      // included (`script root = fleet` written before the first sync).
      NSC_LOG_ERROR_STD("The folder above the scripts folder, " + layout.base.string() + ", cannot be used as the working directory (" +
                        (base_error ? base_error.message() : std::string("it does not exist")) +
                        "): external scripts run as they did without a script root until it can");
      layout.base = get_base_path();
      site->root = layout.base.string();
    }
    NSC_DEBUG_MSG_STD("Scripts in " + layout.scripts.string() + ", run from " + site->root);
    provider_.reset(new script_provider(get_id(), get_core(), settings.alias().get_settings_path("scripts"), layout, wrappings));

    // clang-format off
    settings.alias().add_path_to_settings()

      ("External script settings", "General settings for the external scripts module (CheckExternalScripts).")

      ("scripts", sh::fun_values_path([this] (auto key, auto value) { this->add_command(key, value); }),
      "External scripts", "A list of scripts available to run from the CheckExternalScripts module. Syntax is: `command=script arguments`.\n"
      "The value is a command line handed to the operating system, not a path the agent resolves, so it is NOT searched for and "
      "`${...}` path tokens are NOT expanded here: `${scripts}/check_foo.sh` reaches the shell literally and fails. A name with no "
      "directory separator (`check_foo.sh`) is looked up on PATH rather than in the script folder. A relative name that does contain "
      "one (`scripts/check_foo.sh`) is resolved against the service's working directory, which is the installation directory on "
      "Windows and whatever the unit or init script set on Linux - so prefer an absolute path unless you are keeping the "
      "conventional `scripts\\check_foo.bat` form.",
      "SCRIPT", "For more configuration options add a dedicated section (if you add a new section you can customize the user and various other advanced features)")

      ("wrapped scripts", sh::fun_values_path([this] (auto key, auto value) { this->add_wrapping(key, value); }),
      "Wrapped scripts", "A list of wrapped scripts (ie. script using a template mechanism).\nThe template used will be defined by the extension of the script. Thus a foo.ps1 will use the ps1 wrapping from the wrappings section.",
      "WRAPPED SCRIPT", "A wrapped script definitions")

      ;
    // clang-format on
    settings.register_all();
    settings.notify();

    if (!scriptDirectory.empty()) {
      addAllScriptsFrom(scriptDirectory);
    }

    aliases_.add_samples(nscapi::settings_proxy::create(get_id(), get_core()));
    aliases_.add_missing(nscapi::settings_proxy::create(get_id(), get_core()), "default", "");

    // Published only now, with the scripts the settings walk registered: a
    // query racing the reload runs against the old site or the new one.
    std::atomic_store(&launch_, std::shared_ptr<const launch_site>(site));

    nscapi::core_helper core(get_core(), get_id());
    for (const std::shared_ptr<alias::command_object> &o : aliases_.get_object_list()) {
      const std::string arguments = o->get_argument();
      core.register_alias(o->get_alias(), "Alias for: " + o->command + (arguments.empty() ? "" : " " + arguments));
    }
  } catch (...) {
    NSC_LOG_ERROR_EX("loading");
    return false;
  }
  return true;
}
namespace {
// The listing as records: the path below the root as the id, the spelling a
// setting takes, and the file name.
void describe_scripts(const std::list<scripts::files::listed_script> &listed, nscapi::discovery::response &response) {
  for (const scripts::files::listed_script &s : listed) response.record(s.id).value("script", s.script).value("name", s.name);
}
}  // namespace

void CheckExternalScripts::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() != "scripts.external") return;
  // The folder `ext-scr list` walks, spelled as it spells it: what
  // `ext-scr add` and a command setting take.
  if (!provider_) return response.failed("External scripts are not loaded");
  describe_scripts(scripts::files::list_for_discovery(provider_->get_root(), provider_->get_layout().base), response);
}

// Shutdown's first phase, before any module is unloaded. A script still
// running is a call in flight inside this module, and the unload that follows
// waits for those, refuses after 5s and leaves the module loaded - so the
// kill_all() in unloadModule never ran, and the script and everything it
// started outlived the agent (Ticket #205). Ending them here lets the call
// return before that wait starts. Other modules' servers and schedules are
// still taking work at this point, so scripts are also refused from here on:
// one started after the kill would hold up the unload exactly as before.
void CheckExternalScripts::prepareShutdown() { process::shut_down(); }

bool CheckExternalScripts::unloadModule() {
  process::kill_all();
  return true;
}

bool CheckExternalScripts::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage::Request &request,
                                           PB::Commands::ExecuteResponseMessage::Response *response, const PB::Commands::ExecuteRequestMessage &) {
  std::string command = request.command();
  if (command == "ext-scr" && request.arguments_size() > 0)
    command = request.arguments(0);
  else if (command.empty() && target_mode == NSCAPI::target_module && request.arguments_size() > 0)
    command = request.arguments(0);
  else if (command.empty() && target_mode == NSCAPI::target_module)
    command = "help";
  try {
    if (command == "help") {
      nscapi::protobuf::functions::set_response_bad(*response, "Usage: nscp ext-scr [add|list|show|install|delete] --help");
      return true;
    } else {
      if (!provider_) {
        nscapi::protobuf::functions::set_response_bad(*response, "Failed to create provider");
        return true;
      }
      extscr_cli client(provider_);
      return client.run(command, request, response);
    }
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Error: " + utf8::utf8_from_native(e.what()));
    return true;
  } catch (...) {
    nscapi::protobuf::functions::set_response_bad(*response, "Error: ");
    return true;
  }
  return false;
}

void CheckExternalScripts::add_command(std::string key, std::string arg) {
  try {
    if (!provider_) {
      NSC_LOG_ERROR("Failed to add (no provider): " + key);
      return;
    }
    provider_->add_command(key, arg);
    if (arg.find("$ARG") != std::string::npos) {
      if (!allowArgs_) {
        NSC_DEBUG_MSG_STD("Detected a $ARG??$ expression with allowed arguments flag set to false (perhaps this is not the intent)");
      }
    }
    if (arg.find("%ARG") != std::string::npos) {
      if (!allowArgs_) {
        NSC_DEBUG_MSG_STD("Detected a %ARG??% expression with allowed arguments flag set to false (perhaps this is not the intent)");
      }
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add: " + key);
  }
}
void CheckExternalScripts::add_alias(std::string key, std::string arg) {
  try {
    aliases_.add(nscapi::settings_proxy::create(get_id(), get_core()), key, arg);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add: " + key);
  }
}

void CheckExternalScripts::add_wrapping(std::string key, std::string command) {
  if (!provider_) {
    NSC_LOG_ERROR("Failed to add: " + key);
    return;
  }
  add_command(key, provider_->generate_wrapped_command(command));
}

void CheckExternalScripts::query_fallback(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                                          const PB::Commands::QueryRequestMessage &) {
  if (!provider_) {
    NSC_LOG_ERROR_STD("No provider found: " + request.command());
    nscapi::protobuf::functions::set_response_bad(*response, "No command or alias found matching: " + request.command());
    return;
  }
  commands::command_object_instance command_def = provider_->find_command(request.command());

  std::list<std::string> args;
  for (int i = 0; i < request.arguments_size(); ++i) {
    args.push_back(request.arguments(i));
  }
  if (command_def) {
    handle_command(*command_def, args, response);
    return;
  }
  alias::command_object_instance alias_def = aliases_.find_object(request.command());
  if (alias_def) {
    handle_alias(*alias_def, args, response);
    return;
  }
  NSC_LOG_ERROR_STD("No command or alias found matching: " + request.command());
  nscapi::protobuf::functions::set_response_bad(*response, "No command or alias found matching: " + request.command());
}

void CheckExternalScripts::handle_command(const commands::command_object &cd, const std::list<std::string> &args,
                                          PB::Commands::QueryResponseMessage::Response *response) {
  std::string cmdline = cd.command;
  std::string all, allesc;
  // argv-form of the substituted command. We always build this when we have
  // a parseable template, so the OS launcher can use execvp / CreateProcess
  // with lpApplicationName instead of going through a shell or relying on
  // CreateProcess to re-tokenise the command line. This is what closes
  // attacker-controlled $ARGn$ from becoming extra argv tokens / shell
  // metacharacters.
  //
  // With one exception, handled below: a .bat or .cmd target still goes through
  // cmd.exe, because CreateProcess cannot execute a batch file and re-launches
  // `cmd.exe /c` for it. argv isolation pins WHICH program runs but not how
  // cmd.exe parses the line it is handed, so those arguments are validated
  // against the shell set.
  //
  // parse_command uses boost::escaped_list_separator with `\` as the escape
  // character, which throws "unknown escape sequence" the moment it sees a
  // backslash followed by anything other than `\`, ` ` or `"`. Windows-style
  // template paths like `scripts\foo.bat` therefore cannot be tokenised by
  // it. Catch the exception, log it, and fall back to the legacy single-
  // string command form (the same fallback used below for malformed
  // templates) so existing operator configurations keep working.
  std::vector<std::string> argv_template;
  std::string template_parse_error;
  try {
    str::utils::parse_command(cd.command, argv_template);
  } catch (const std::exception &e) {
    // Most commonly: a Windows-style backslash path in the template (e.g.
    // `scripts\foo.bat`) trips boost's escape-sequence parser. The legacy
    // single-string path below is fine for these; the only thing lost is
    // the argv-isolation hardening.
    argv_template.clear();
    template_parse_error = e.what();
  }
  std::vector<std::string> argv;
  bool argv_ok = template_parse_error.empty();
  // A .bat or .cmd target is a shell target whether or not argv isolation is
  // available: CreateProcess cannot run a batch file, so it re-launches
  // `cmd.exe /c <command line>` and cmd.exe re-parses that line by its own
  // rules. lpApplicationName pins which program runs, but not how cmd.exe
  // reads the arguments - `%VAR%` still expands, `^` still escapes, and a CR
  // or LF ends the statement so whatever follows is parsed as a fresh command.
  // So hold the caller's argument values to the stricter shell set here too,
  // not only on the single-string fallback below. (Harmless on Unix, where a
  // file named .bat is not special; the check is on the name because that is
  // what decides cmd.exe's involvement on the platform where it matters.)
  // The template's first token. When parse_command could not tokenise it (a
  // backslash path, which is the common Windows case) fall back to reading the
  // token by hand - honouring a quoted path, since `"C:\Program Files\x.bat"`
  // is exactly the shape that would otherwise be missed.
  const auto first_token = [](const std::string &command) -> std::string {
    if (!command.empty() && command.front() == '"') {
      const std::string::size_type close = command.find('"', 1);
      if (close != std::string::npos) return command.substr(1, close - 1);
    }
    return command.substr(0, command.find_first_of(" \t"));
  };
  const std::string target_program = argv_template.empty() ? first_token(cd.command) : argv_template[0];
  const bool batch_target = process::is_batch_target(target_program);
  const char *arg_metachars = batch_target ? SHELL_METACHARS : NASTY_METACHARS;
  std::vector<std::string> validated_user_args;
  if (allowArgs_) {
    int i = 1;
    validated_user_args.reserve(args.size());
    for (const std::string &str : args) {
      // A NUL is refused whatever `allow nasty characters` says, because it is
      // not a metacharacter the operator can decide to allow: CreateProcessW
      // reads lpCommandLine as a C string, so an argument of `x\0` truncates
      // the command line there and every operator-fixed argument after the
      // substitution point silently disappears - `check.exe $ARG1$ --read-only`
      // becomes `check.exe x`. Protobuf strings carry NUL and REST forwards URL
      // parameters verbatim, so a caller can send one. On unix only the single
      // argv element is truncated, which is still not what the template says.
      if (str.find('\0') != std::string::npos) {
        nscapi::protobuf::functions::set_response_bad(*response, "Request contained a NUL byte in an argument, which would truncate the command line.");
        return;
      }
      // `arg_metachars` rather than NASTY_METACHARS: a batch target is held to
      // the stricter shell set, because cmd.exe re-parses the line this builds.
      if (!allowNasty_ && str.find_first_of(arg_metachars) != std::string::npos) {
        if (batch_target) {
          NSC_LOG_ERROR_STD("Refusing '" + cd.get_alias() +
                            "': the command runs a .bat/.cmd file, which Windows executes through cmd.exe, so arguments are held to the stricter shell "
                            "rules. Rewrite the script as an .exe or a .ps1 invoked explicitly, or set /settings/external scripts/allow nasty "
                            "characters=true to override.");
        }
        nscapi::protobuf::functions::set_response_bad(*response,
                                                      "Request contained illegal characters set /settings/external scripts/allow nasty characters=true!");
        return;
      }
      str::utils::replace(cmdline, "$ARG" + str::xtos(i) + "$", str);
      str::utils::replace(cmdline, "%ARG" + str::xtos(i) + "%", str);
      str::format::append_list(all, str, " ");
      str::format::append_list(allesc, "\"" + str + "\"", " ");
      validated_user_args.push_back(str);
      i++;
    }
    str::utils::replace(cmdline, "$ARGS$", all);
    str::utils::replace(cmdline, "%ARGS%", all);
    str::utils::replace(cmdline, "$ARGS\"$", allesc);
    str::utils::replace(cmdline, "%ARGS\"%", allesc);

    // Token-level substitution. Each token is treated as a single argv
    // element, even if its substitution contains spaces or metacharacters.
    // $ARGS$ / %ARGS% (with or without the quoted variant) splat into the
    // current position as N argv elements.
    for (const std::string &tok : argv_template) {
      bool splat = false;
      if (tok == "$ARGS$" || tok == "%ARGS%" || tok == "$ARGS\"$" || tok == "%ARGS\"%") {
        for (const auto &ua : validated_user_args) argv.push_back(ua);
        splat = true;
      }
      if (splat) continue;
      std::string sub = tok;
      int j = 1;
      for (const auto &ua : validated_user_args) {
        str::utils::replace(sub, "$ARG" + str::xtos(j) + "$", ua);
        str::utils::replace(sub, "%ARG" + str::xtos(j) + "%", ua);
        j++;
      }
      // Defensive: a $ARGS$ embedded inside another token (rare and not well
      // defined) collapses into a space-joined single argv element rather
      // than splatting. Operators who hit this should use one of the four
      // standalone splat forms above.
      str::utils::replace(sub, "$ARGS$", all);
      str::utils::replace(sub, "%ARGS%", all);
      str::utils::replace(sub, "$ARGS\"$", allesc);
      str::utils::replace(sub, "%ARGS\"%", allesc);
      argv.push_back(sub);
    }
  } else if (args.size() > 0) {
    NSC_LOG_ERROR_STD("Arguments not allowed in CheckExternalScripts set /settings/external scripts/allow arguments=true");
    nscapi::protobuf::functions::set_response_bad(*response, "Arguments not allowed see the agent log for details");
    return;
  } else {
    argv = argv_template;
  }

  if (argv_template.empty() || argv.empty()) {
    // Tokeniser couldn't produce an argv (either parse_command threw - most
    // often on a Windows-style backslash path - or the template was empty
    // after parsing). The legacy single-string command path still works;
    // we just lose the argv-isolation mitigation for this command. Log at
    // debug so operators can opt in to diagnostics without flooding the
    // log on every Windows install.
    NSC_DEBUG_MSG_STD("argv-isolation disabled for '" + cd.get_alias() + "' (using legacy single-string command form)" +
                      (template_parse_error.empty() ? "" : ": " + template_parse_error));
    argv_ok = false;
  }

  // When argv-isolation is unavailable the command is handed to /bin/sh -c
  // (popen) as a single string. The per-arg NASTY_METACHARS check above
  // intentionally permits %()$ so internal check syntax keeps working, but
  // those characters enable shell injection here, so apply the stricter
  // SHELL_METACHARS set to the user-supplied argument values on this fallback
  // path only (operators can still opt out with `allow nasty characters`).
  if (!argv_ok && !allowNasty_ && !validated_user_args.empty()) {
    for (const std::string &ua : validated_user_args) {
      if (ua.find_first_of(SHELL_METACHARS) != std::string::npos) {
        NSC_LOG_ERROR_STD("Refusing '" + cd.get_alias() +
                          "': argument contains shell metacharacters and argv-isolation is unavailable for this command (the template is not argv-safe, "
                          "e.g. it uses a backslash path). Fix the command template or set /settings/external scripts/allow nasty characters=true to override.");
        nscapi::protobuf::functions::set_response_bad(
            *response, "Request contained illegal characters for the shell fallback path; see the agent log (allow nasty characters=true to override).");
        return;
      }
    }
  }

  if (cmdline.find("$ARG") != std::string::npos) {
    NSC_DEBUG_MSG_STD("Possible missing argument in: " + cmdline);
  }
  if (cmdline.find("%ARG") != std::string::npos) {
    NSC_DEBUG_MSG_STD("Possible missing argument in: " + cmdline);
  }
  NSC_TRACE_ENABLED() { NSC_TRACE_MSG(cd.get_alias() + " command line: " + cmdline); }

#ifndef WIN32
  // The run-as settings are a Windows feature (LogonUser + CreateProcessAsUser).
  // The Unix launcher used to ignore them silently, so a script configured with
  // `user = nobody` ran as the service identity. Fail the command loudly: sudo
  // in the command line is the supported way to change identity on Linux, and
  // an operator who set these keys believes the script is sandboxed when it is
  // not. The launcher refuses too; this is the copy that reaches the log.
  if (!cd.user.empty() || !cd.domain.empty() || !cd.password.empty()) {
    NSC_LOG_ERROR_STD("Refusing '" + cd.get_alias() +
                      "': the user, domain and password script settings are only supported on Windows. On Linux prefix the command with sudo (for "
                      "example `command = sudo -n -u <user> /path/to/script`) and grant it in sudoers, then remove the user/domain/password keys from "
                      "[/settings/external scripts/scripts/" +
                      cd.get_alias() + "].");
    nscapi::protobuf::functions::set_response_bad(
        *response, "Refusing to run " + cd.get_alias() +
                       ": the user, domain and password settings are only supported on Windows; on Linux prefix the command with sudo (for example "
                       "`command = sudo -n -u <user> /path/to/script`) and grant it in sudoers instead");
    return;
  }
#endif

  // One load of the pair: a reload replacing it meanwhile leaves this command
  // with the old folder for both, never one of each.
  const std::shared_ptr<const launch_site> site = std::atomic_load(&launch_);
  process::exec_arguments arg(site ? site->root : std::string(get_base_path()), cmdline, timeout, cd.encoding, cd.session, cd.display, !cd.no_fork,
                              kill_tree);
  if (site) arg.working_directory = site->working_directory;
  if (argv_ok) {
    arg.argv = argv;
  }
  if (!cd.user.empty()) {
    arg.user = cd.user;
    arg.domain = cd.domain;
    arg.password = cd.password;
  }
  arg.alias = cd.get_alias();
  arg.ignore_perf = cd.ignore_perf;
  arg.session = cd.session;
  arg.display = cd.display;
  std::string output;
  int result = process::execute_process(arg, output);
  NSC_TRACE_ENABLED() {
    NSC_TRACE_MSG(cd.get_alias() + " return code: " + str::xtos(result));
    NSC_TRACE_MSG(cd.get_alias() + " output: " + output);
  }
  if (!nscapi::plugin_helper::isNagiosReturnCode(result)) {
    nscapi::protobuf::functions::set_response_bad(*response, "The command (" + cd.get_alias() + ") returned an invalid return code: " + str::xtos(result));
    return;
  }
  std::string message, perf;
  std::string::size_type pos = output.find_last_not_of("\n\r ");
  if (pos != std::string::npos) {
    if (pos == output.size())
      output = output.substr(0, pos);
    else
      output = output.substr(0, pos + 1);
  }
  if (output.empty()) output = "No output available from command (" + arg.alias + ").";

  if (!arg.ignore_perf) {
    pos = output.find('|');
    if (pos != std::string::npos) {
      ::PB::Commands::QueryResponseMessage_Response_Line *line = response->add_lines();
      line->set_message(output.substr(0, pos));
      nscapi::protobuf::functions::parse_performance_data(line, output.substr(pos + 1));
    } else {
      response->add_lines()->set_message(output);
    }
  } else {
    response->add_lines()->set_message(output);
  }

  response->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(result));
}

void CheckExternalScripts::handle_alias(const alias::command_object &cd, const std::list<std::string> &src_args,
                                        PB::Commands::QueryResponseMessage::Response *response) {
  std::list<std::string> args = cd.arguments;
  bool missing_args = false;
  for (const std::string &s : src_args) {
    if (s == "help-pb") {
      std::stringstream ss;
      int i = 1;
      // TODO: CHange this top use protobuffer!
      // Enumerate $ARGn$ / %ARGn% placeholders in ascending order, one index at
      // a time, stopping at the first index that appears in no argument. The
      // previous form incremented `i` up to four times inside a single inner
      // pass (once per str::xtos(i++)), so the index probed by find() differed
      // from the one printed and whole numbers were skipped.
      bool found = true;
      while (found) {
        found = false;
        const std::string arg_dollar = "$ARG" + str::xtos(i) + "$";
        const std::string arg_percent = "%ARG" + str::xtos(i) + "%";
        for (std::string &arg : args) {
          if (arg.find(arg_dollar) != std::string::npos) {
            ss << arg_dollar << ",false,," << arg << "\n";
            found = true;
          }
          if (arg.find(arg_percent) != std::string::npos) {
            ss << arg_percent << ",false,," << arg << "\n";
            found = true;
          }
        }
        ++i;
      }
      nscapi::protobuf::functions::set_response_good(*response, ss.str());
      return;
    }
  }

  for (std::string &arg : args) {
    int i = 1;
    for (const std::string &str : src_args) {
      str::utils::replace(arg, "$ARG" + str::xtos(i) + "$", str);
      str::utils::replace(arg, "%ARG" + str::xtos(i) + "%", str);
      i++;
    }
    if (arg.find("$ARG") != std::string::npos) missing_args = true;
    if (arg.find("%ARG") != std::string::npos) missing_args = true;
  }
  if (missing_args) {
    NSC_DEBUG_MSG("Potential missing argument for: " + cd.get_alias());
  }
  std::string buffer;
  nscapi::core_helper ch(get_core(), get_id());
  if (!ch.simple_query(cd.command, args, buffer)) {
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
