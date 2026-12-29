// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "icinga_agent_ifw.hpp"

#include <json/accessors.hpp>

#include <initializer_list>

#include "icinga_agent_arguments.hpp"
#include "icinga_agent_ifw_thresholds.hpp"
#include "icinga_agent_json.hpp"

namespace json = boost::json;

namespace icinga_agent {

namespace {

std::string lower(const std::string &text) {
  std::string out = text;
  for (char &c : out) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  return out;
}

const char *const plugin_prefix = "invoke-icingacheck";

// Values are sometimes quoted for PowerShell on the way in ('C:').
std::string unquoted(const std::string &value) {
  if (value.size() >= 2 && value.front() == '\'' && value.back() == '\'') return value.substr(1, value.size() - 2);
  return value;
}

// ---------------------------------------------------------------------------
// The parameters of one call, each used at most once. What is left when a
// translation is done is what it had no use for.
// ---------------------------------------------------------------------------
class call {
 public:
  call(const std::string &command, const json::object &macros) : parameters_(read_ifw_parameters(command, macros)) {}

  // The value of a parameter, none when it was not given.
  boost::optional<std::string> value(const char *name) {
    const auto it = parameters_.find(name);
    if (it == parameters_.end() || it->second.values.empty()) return boost::none;
    const std::string first = it->second.values.front();
    parameters_.erase(it);
    return first;
  }

  std::vector<std::string> values(const char *name) {
    const auto it = parameters_.find(name);
    if (it == parameters_.end()) return {};
    const std::vector<std::string> out = it->second.values;
    parameters_.erase(it);
    return out;
  }

  bool flag(const char *name) {
    const auto it = parameters_.find(name);
    if (it == parameters_.end()) return false;
    // A switch may arrive as a value instead ({"value": "$x$"} in
    // ifw_api_arguments): it is then set by what the value says, so that a
    // false one does not turn the switch on by being there.
    const ifw_parameter parameter = it->second;
    parameters_.erase(it);
    if (parameter.is_switch) return true;
    for (const std::string &value : parameter.values) {
      const std::string text = lower(unquoted(value));
      if (text.empty() || text == "false" || text == "$false" || text == "0" || text == "no") return false;
    }
    return !parameter.values.empty();
  }

  // Parameters that change how the plugin prints, not what it checks.
  void ignore(std::initializer_list<const char *> names) {
    for (const char *name : names) parameters_.erase(name);
  }

  // Everything still here was asked for and has no counterpart.
  void done() const {
    if (parameters_.empty()) return;
    std::string names;
    for (const auto &entry : parameters_) names += (names.empty() ? "-" : ", -") + entry.first;
    throw translation_error("the parameter" + std::string(parameters_.size() > 1 ? "s " : " ") + names +
                            (parameters_.size() > 1 ? " have" : " has") + " no counterpart in the NSClient++ query");
  }

 private:
  ifw_parameters parameters_;
};

std::string range_of(const std::string &threshold, const ifw_measure measure, const char *parameter) {
  try {
    return ifw_range(threshold, measure);
  } catch (const threshold_error &e) {
    throw translation_error(std::string("-") + parameter + ": " + e.what());
  }
}

std::string expression_of(const std::string &threshold, const ifw_measure measure, const std::string &keyword, const char *parameter) {
  try {
    return ifw_expression(threshold, measure, keyword);
  } catch (const threshold_error &e) {
    throw translation_error(std::string("-") + parameter + ": " + e.what());
  }
}

// -Warning and -Critical as the query's -w / -c, when the query's short form
// bounds the value the plugin compares. A side without a threshold never
// alerted in the plugin, so the query's own default must not apply either.
void short_sides(call &c, std::list<std::string> &arguments, const ifw_measure measure) {
  const boost::optional<std::string> warning = c.value("warning");
  const boost::optional<std::string> critical = c.value("critical");
  arguments.push_back("w=" + (warning ? range_of(warning.value(), measure, "Warning") : std::string("none")));
  arguments.push_back("c=" + (critical ? range_of(critical.value(), measure, "Critical") : std::string("none")));
}

// The same two as expressions on `keyword`, for a query whose short form
// bounds something else.
void expression_sides(call &c, std::list<std::string> &arguments, const ifw_measure measure, const std::string &keyword) {
  const boost::optional<std::string> warning = c.value("warning");
  const boost::optional<std::string> critical = c.value("critical");
  arguments.push_back("warning=" + (warning ? expression_of(warning.value(), measure, keyword, "Warning") : std::string("none")));
  arguments.push_back("critical=" + (critical ? expression_of(critical.value(), measure, keyword, "Critical") : std::string("none")));
}

// "C", "c:", "C:\" as the drive the query takes; anything else (a volume
// label, a mount point) as it is.
std::string drive_of(const std::string &partition) {
  std::string letter = unquoted(partition);
  while (!letter.empty() && (letter.back() == ':' || letter.back() == '\\' || letter.back() == '/')) letter.pop_back();
  if (letter.size() == 1 && ((letter[0] >= 'a' && letter[0] <= 'z') || (letter[0] >= 'A' && letter[0] <= 'Z'))) {
    return std::string(1, static_cast<char>(letter[0] >= 'a' ? letter[0] - 'a' + 'A' : letter[0])) + ":";
  }
  return unquoted(partition);
}

std::string quoted(const std::string &value, const char *parameter) {
  if (value.find('\'') != std::string::npos) throw translation_error(std::string("-") + parameter + " cannot contain a quote");
  return "'" + value + "'";
}

// ---------------------------------------------------------------------------
// The plugins.
// ---------------------------------------------------------------------------

// Invoke-IcingaCheckCPU: the load of every core and of the system, in
// percent, against the same two thresholds.
translated_command check_cpu(call &c) {
  translated_command out;
  out.query = "check_cpu";
  // -ThresholdInterval asks for an average the Icinga for Windows daemon
  // collected; the collector here keeps the same kind of windows.
  if (const boost::optional<std::string> interval = c.value("thresholdinterval")) out.arguments.push_back("time=" + unquoted(interval.value()));
  const bool overall_only = c.flag("overallonly");
  const std::string core = lower(unquoted(c.value("core").get_value_or("*")));
  std::string bare;
  for (const char ch : core) {
    if (ch != '_') bare += ch;
  }
  if (overall_only || bare.find("total") != std::string::npos) {
    // The query's own default: the total alone.
  } else if (bare == "*") {
    out.arguments.push_back("filter=none");
  } else if (!bare.empty() && bare.find_first_not_of("0123456789") == std::string::npos) {
    out.arguments.push_back("filter=core = 'core " + bare + "'");
  } else {
    throw translation_error("-Core '" + core + "' is not a core number, * or _Total");
  }
  short_sides(c, out.arguments, ifw_measure::percent);
  // The load here never exceeds 100, and the process list is the plugin's
  // own extra output.
  c.ignore({"limit100percent", "disableprocesslist"});
  return out;
}

// Invoke-IcingaCheckMemory: the physical memory in use. Its page file and
// pages/sec thresholds are separate measurements with queries of their own.
translated_command check_memory(call &c) {
  translated_command out;
  out.query = "check_memory";
  out.arguments.push_back("type=physical");
  expression_sides(c, out.arguments, ifw_measure::size, "used");
  // Which page files the plugin lists only matters with a page file threshold.
  c.ignore({"includepagefile", "excludepagefile"});
  return out;
}

// Invoke-IcingaCheckPartitionSpace (free space) and
// Invoke-IcingaCheckUsedPartitionSpace (the same plugin with -CheckUsedSpace).
translated_command partition_space(call &c, const bool used_by_default) {
  translated_command out;
  out.query = "check_drivesize";
  const bool used = c.flag("checkusedspace") || used_by_default;
  const std::vector<std::string> include = c.values("include");
  for (const std::string &partition : include) out.arguments.push_back("drive=" + drive_of(partition));
  // The plugin only ever looks at fixed disks (Win32_Volume with DriveType 3).
  // Without -Include the query would walk every drive, a CD-ROM or a config
  // drive that is always full among them.
  if (include.empty()) out.arguments.push_back("filter=mounted = 1 and type = 'fixed'");
  for (const std::string &partition : c.values("exclude")) out.arguments.push_back("exclude=" + drive_of(partition));
  for (const std::string &partition : c.values("requiredpartition")) out.arguments.push_back("require=" + drive_of(partition));
  if (used) {
    expression_sides(c, out.arguments, ifw_measure::size, "used");
  } else {
    short_sides(c, out.arguments, ifw_measure::size);
  }
  if (c.flag("ignoreemptychecks")) out.arguments.push_back("empty-state=ok");
  return out;
}

// Invoke-IcingaCheckUptime: the uptime in seconds.
translated_command check_uptime(call &c) {
  translated_command out;
  out.query = "check_uptime";
  short_sides(c, out.arguments, ifw_measure::duration);
  return out;
}

// The state names of Get-Service as the query spells them.
std::string service_state(const std::string &status) {
  static const std::map<std::string, std::string> states = {
      {"running", "running"},       {"stopped", "stopped"},           {"paused", "paused"},         {"startpending", "starting"},
      {"stoppending", "stopping"},  {"continuepending", "continuing"}, {"pausepending", "pausing"},
  };
  const auto it = states.find(lower(unquoted(status)));
  if (it == states.end()) throw translation_error("-Status '" + status + "' is not a service state");
  return it->second;
}

// The start types of the query that a startup type of Get-Service covers.
// "Automatic" is four of them: the query tells a delayed and a
// trigger-started automatic service apart, the plugin does not.
std::vector<std::string> start_types(const std::string &type) {
  static const std::map<std::string, std::vector<std::string>> types = {
      {"automatic", {"auto", "delayed", "auto_trigger", "delayed_trigger"}},
      {"manual", {"demand"}},
      {"disabled", {"disabled"}},
      {"boot", {"boot"}},
      {"system", {"system"}},
  };
  const auto it = types.find(lower(unquoted(type)));
  if (it == types.end()) throw translation_error("-FilterStartupType '" + type + "' has no counterpart");
  return it->second;
}

// Invoke-IcingaCheckService: the named services are in -Status (Running by
// default), and one that is not counts as -OverrideNotOk (Critical). Without
// a service it is every automatic service, which is the query's own default.
translated_command check_service(call &c) {
  translated_command out;
  out.query = "check_service";
  const std::vector<std::string> services = c.values("service");
  const boost::optional<std::string> status = c.value("status");
  const std::string not_ok = lower(unquoted(c.value("overridenotok").get_value_or("critical")));
  const std::vector<std::string> startup = c.values("filterstartuptype");
  for (const std::string &service : c.values("exclude")) out.arguments.push_back("exclude=" + unquoted(service));
  // -MitigateUnknown only changes what an empty result is called.
  c.ignore({"mitigateunknown"});
  // The query's own summary lists the critical services and then the warning
  // ones as "delayed", which reads as "WARNING: , delayed (...)" when nothing
  // is critical - with a named service and with every automatic one alike.
  const std::string summary = "top-syntax=${status}: ${problem_list}";
  if (services.empty()) {
    // Spelling out what the plugin does anyway changes nothing: running,
    // automatic services.
    const bool running = !status || lower(unquoted(status.value())) == "running";
    const bool automatic = startup.empty() || (startup.size() == 1 && lower(unquoted(startup.front())) == "automatic");
    if (!running || not_ok != "critical" || !automatic) {
      throw translation_error("-Status, -OverrideNotOk and -FilterStartupType need -Service: without one the query checks every automatic service its own way");
    }
    out.arguments.push_back(summary);
    return out;
  }
  for (const std::string &service : services) out.arguments.push_back("service=" + unquoted(service));
  if (!startup.empty()) {
    std::string types;
    for (const std::string &type : startup) {
      for (const std::string &name : start_types(type)) types += (types.empty() ? "" : ", ") + quoted(name, "FilterStartupType");
    }
    out.arguments.push_back("filter=start_type in (" + types + ")");
  }
  const std::string wrong = "state != " + quoted(service_state(status.get_value_or("Running")), "Status");
  if (not_ok == "critical") {
    out.arguments.push_back("warning=none");
    out.arguments.push_back("critical=" + wrong);
  } else if (not_ok == "warning") {
    out.arguments.push_back("warning=" + wrong);
    out.arguments.push_back("critical=none");
  } else if (not_ok == "ok") {
    out.arguments.push_back("warning=none");
    out.arguments.push_back("critical=none");
  } else {
    throw translation_error("-OverrideNotOk '" + not_ok + "' has no counterpart (Ok, Warning or Critical)");
  }
  out.arguments.push_back(summary);
  return out;
}

// Invoke-IcingaCheckProcessCount without -Process: the number of processes.
translated_command process_count(call &c) {
  translated_command out;
  out.query = "check_process";
  if (!c.values("process").empty()) {
    throw translation_error("-Process is not translated yet: the plugin counts each named process on its own. Use check_process in an alias");
  }
  out.arguments.push_back("process=*");
  expression_sides(c, out.arguments, ifw_measure::count, "count");
  out.arguments.push_back("top-syntax=${status}: ${count} processes");
  out.arguments.push_back("ok-syntax=${status}: ${count} processes");
  return out;
}

// An expression that matches `name` and nothing else, whatever the case: the
// plugin looks a user up without regard to it, as Windows does, and the
// filter's `=` on a text is exact. Anything that is not a letter or a digit
// is put in a class of its own, so that it stands for itself.
std::string user_expression(const std::string &name) {
  if (name.empty()) throw translation_error("-Username cannot be empty");
  std::string out = "(?i)";
  for (const char ch : name) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ' ' || c >= 0x80) {
      out += ch;
    } else if (ch == '\\' || ch == '^' || ch == '[' || ch == ']' || ch == '\'' || c < 0x20) {
      throw translation_error("-Username '" + name + "' is not an account name as a session has it: give it without a domain");
    } else {
      out += std::string("[") + ch + "]";
    }
  }
  return out;
}

// Invoke-IcingaCheckUsers: the number of logged-on users, or the number of
// sessions of one named user. The plugin counts every logon session Windows
// keeps (Win32_LoggedOnUser: SYSTEM, the window manager and the services
// among them); the query counts the sessions somebody is logged on to.
translated_command check_users(call &c) {
  translated_command out;
  out.query = "check_users";
  const std::vector<std::string> users = c.values("username");
  if (users.size() > 1) {
    throw translation_error("-Username with more than one user is not translated: the plugin holds each user against the thresholds on its own. "
                            "Use one service per user, or check_users in an alias");
  }
  if (!users.empty()) out.arguments.push_back("filter=user regexp '" + user_expression(unquoted(users.front())) + "'");
  expression_sides(c, out.arguments, ifw_measure::count, "count");
  // Nobody logged on is a count of zero to the plugin, which a threshold such
  // as "1:" alerts on; the query's own default calls an empty result OK
  // before the thresholds are read.
  out.arguments.push_back("empty-state=ignored");
  return out;
}

typedef translated_command (*translator)(call &);

const std::map<std::string, translator> &plugins() {
  static const std::map<std::string, translator> table = {
      {"invoke-icingacheckcpu", check_cpu},
      {"invoke-icingacheckmemory", check_memory},
      {"invoke-icingacheckpartitionspace", [](call &c) { return partition_space(c, false); }},
      {"invoke-icingacheckusedpartitionspace", [](call &c) { return partition_space(c, true); }},
      {"invoke-icingacheckuptime", check_uptime},
      {"invoke-icingacheckservice", check_service},
      {"invoke-icingacheckprocesscount", process_count},
      {"invoke-icingacheckusers", check_users},
  };
  return table;
}

}  // namespace

bool is_ifw_plugin(const std::string &command) { return lower(command).compare(0, std::string(plugin_prefix).size(), plugin_prefix) == 0; }

ifw_parameters read_ifw_parameters(const std::string &command, const json::object &macros) {
  ifw_parameters out;
  if (const json::object *arguments = json_accessors::get_obj(macros, "ifw_api_arguments")) {
    for (const auto &entry : *arguments) {
      const argument_spec spec = parse_argument_spec(std::string(entry.key()), entry.value());
      if (spec.key.empty() || !argument_enabled(spec, macros)) continue;
      const boost::optional<std::vector<std::string>> values = resolve_argument_values(spec, macros);
      if (!values) continue;
      ifw_parameter parameter;
      parameter.is_switch = values.value().empty();
      parameter.values = values.value();
      out[lower(spec.key)] = parameter;
    }
    return out;
  }
  // Icinga<Plugin>_<Type>_<Parameter>: "invoke-icingacheckcpu" owns the
  // macros that start with "icingacheckcpu_".
  const std::string prefix = lower(command).substr(std::string("invoke-").size()) + "_";
  for (const auto &entry : macros) {
    const std::string key = lower(std::string(entry.key()));
    if (key.compare(0, prefix.size(), prefix) != 0) continue;
    const std::size_t type_end = key.find('_', prefix.size());
    if (type_end == std::string::npos || type_end + 1 >= key.size()) continue;
    const std::string type = key.substr(prefix.size(), type_end - prefix.size());
    const std::string name = key.substr(type_end + 1);
    ifw_parameter parameter;
    if (type == "switchparameter") {
      if (!json_util::is_truthy(entry.value())) continue;
      parameter.is_switch = true;
    } else {
      parameter.values = json_util::text_list(macros, std::string(entry.key()).c_str());
      if (parameter.values.empty()) continue;
    }
    out[name] = parameter;
  }
  return out;
}

boost::optional<translated_command> translate_ifw_plugin(const std::string &command, const json::object &macros) {
  const auto plugin = plugins().find(lower(command));
  if (plugin == plugins().end()) return boost::none;
  call c(command, macros);
  // How much the plugin prints, and whether it prints performance data, are
  // the plugin's own: the query's output is its own too.
  c.ignore({"verbosity", "noperfdata"});
  translated_command out = plugin->second(c);
  c.done();
  return out;
}

std::vector<std::string> ifw_translations() {
  std::vector<std::string> names;
  for (const auto &entry : plugins()) names.push_back(entry.first);
  return names;
}

}  // namespace icinga_agent
