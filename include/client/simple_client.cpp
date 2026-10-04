// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/function.hpp>
#include <client/diagnostics_renderer.hpp>
#include <client/discovery_renderer.hpp>
#include <client/facts_renderer.hpp>
#include <client/simple_client.hpp>
#include <map>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <set>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <vector>

static void create_registry_query(const nscapi::core_wrapper *core, const std::string &command, const PB::Registry::ItemType &type,
                                  PB::Registry::RegistryResponseMessage &response_message, const bool fetch_all = false) {
  PB::Registry::RegistryRequestMessage rrm;
  PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();
  if (!command.empty()) {
    payload->mutable_inventory()->set_name(command);
    payload->mutable_inventory()->set_fetch_all(true);
  } else if (fetch_all) {
    // Without a name, fetch_all is what makes the core look past the plugins
    // it has already instantiated and scan the module directory. That scan
    // loads every module found, so only ask when the answer is worth it.
    payload->mutable_inventory()->set_fetch_all(true);
  }
  payload->mutable_inventory()->add_type(type);
  std::string pb_response;
  core->registry_query(rrm.SerializeAsString(), pb_response);
  response_message.ParseFromString(pb_response);
}

// --- table rendering ----------------------------------------------------------
//
// Everything the prompt lists used to be tab separated, which lines up only
// while every name is shorter than a tab stop and falls apart the moment a
// description spans lines. A table pads each column to its widest cell and
// keeps the first line of every cell, so a long description does not push the
// rest of the row (or the next row) around.

typedef std::vector<std::string> table_row;

// Whether `command` is `verb`, alone or followed by arguments. The prompt
// hands handle_command() the whole line, so every verb that takes arguments
// has to make this distinction, and `plugin` must not answer to `plugins`.
static bool is_verb(const std::string &command, const std::string &verb) {
  if (command == verb) return true;
  return command.size() > verb.size() && command.compare(0, verb.size(), verb) == 0 && (command[verb.size()] == ' ' || command[verb.size()] == '\t');
}

// The first line of a possibly multi-line text, trimmed. Lists get one line
// per entry; `desc` shows the full text where there is room for it.
static std::string first_line(const std::string &text) {
  std::string line = text.substr(0, text.find('\n'));
  boost::algorithm::trim(line);
  return line;
}

// Render rows as aligned columns, two spaces apart, `indent` spaces in front.
// The last column is not padded, so trailing whitespace never ends up in the
// output.
static std::string render_table(const std::vector<table_row> &rows, const std::size_t indent = 0) {
  std::vector<std::size_t> widths;
  for (const table_row &row : rows) {
    if (row.size() > widths.size()) widths.resize(row.size(), 0);
    for (std::size_t i = 0; i < row.size(); ++i) widths[i] = std::max(widths[i], first_line(row[i]).size());
  }
  std::string out;
  for (const table_row &row : rows) {
    if (!out.empty()) out += "\n";
    std::string line(indent, ' ');
    for (std::size_t i = 0; i < row.size(); ++i) {
      const std::string cell = first_line(row[i]);
      line += cell;
      if (i + 1 < row.size()) line += std::string(widths[i] - cell.size() + 2, ' ');
    }
    boost::algorithm::trim_right(line);
    out += line;
  }
  return out;
}

typedef ::PB::Registry::RegistryResponseMessage::Response::Inventory inventory_entry;

// The marker appended to the name of an experimental item in every listing.
// It is a suffix on the name rather than a column of its own so the tables
// keep the shape they have when nothing is experimental.
static const char *EXPERIMENTAL_MARKER = " (experimental)";

// `name`, with the marker when the registry says the item is experimental.
static std::string decorate_name(const inventory_entry &inv) {
  if (!inv.info().experimental()) return inv.name();
  return inv.name() + EXPERIMENTAL_MARKER;
}

static bool is_loaded(const inventory_entry &inv) {
  for (int i = 0; i < inv.info().metadata_size(); i++) {
    if (inv.info().metadata(i).key() == "loaded" && inv.info().metadata(i).value() == "true") return true;
  }
  return false;
}

// Every inventory entry of a response, or the error the core answered with.
static bool collect_entries(const PB::Registry::RegistryResponseMessage &response_message, std::vector<inventory_entry> &entries, std::string &error) {
  for (const ::PB::Registry::RegistryResponseMessage::Response &pl : response_message.payload()) {
    for (const inventory_entry &i : pl.inventory()) entries.push_back(i);
    if (pl.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
      error = "Error: " + pl.result().message();
      return false;
    }
  }
  return true;
}

// `name  description` for queries and aliases. Nothing found is reported as
// such rather than as an empty screen. Modules have their own renderer, which
// has a loaded marker and a filter to apply - see render_modules.
static std::string render_inventory(const std::vector<PB::Registry::RegistryResponseMessage> &responses) {
  std::vector<table_row> rows;
  for (const PB::Registry::RegistryResponseMessage &response : responses) {
    std::vector<inventory_entry> entries;
    std::string error;
    if (!collect_entries(response, entries, error)) return error;
    for (const inventory_entry &i : entries) rows.push_back({decorate_name(i), i.info().description()});
  }
  return rows.empty() ? "Nothing found" : render_table(rows);
}

// Which modules `plugins` lists. `loaded` is the cheap answer - a walk of the
// core's in-memory plugin list - while the other two need the module-directory
// scan behind fetch_all, because a module nobody has loaded is only visible
// there. That scan reads each file's metadata; it does not start anything.
enum class module_filter { loaded, unloaded, all };

// `plugins [--all|--loaded|--unloaded]`: the modules, with `[X]`/`[ ]` for
// whether each one is running right now. Sorted by name, which is the only
// order that makes the full list readable - the registry hands them over in
// load order, and for `--all` that is a directory scan's order.
static std::string render_modules(const nscapi::core_wrapper *core, const module_filter filter) {
  PB::Registry::RegistryResponseMessage response;
  create_registry_query(core, "", PB::Registry::ItemType::MODULE, response, filter != module_filter::loaded);
  std::vector<inventory_entry> entries;
  std::string error;
  if (!collect_entries(response, entries, error)) return error;

  std::vector<table_row> rows;
  for (const inventory_entry &i : entries) {
    const bool loaded = is_loaded(i);
    if (filter == module_filter::loaded && !loaded) continue;
    if (filter == module_filter::unloaded && loaded) continue;
    rows.push_back({loaded ? "[X]" : "[ ]", decorate_name(i), i.info().description()});
  }
  std::sort(rows.begin(), rows.end(), [](const table_row &a, const table_row &b) { return a[1] < b[1]; });
  if (!rows.empty()) return render_table(rows);
  // Say which question came back empty: "nothing found" after `--unloaded` is
  // a different fact from the same words after `--loaded`.
  if (filter == module_filter::unloaded) return "Every module in the module directory is loaded";
  if (filter == module_filter::loaded) return "No modules are loaded";
  return "No modules found";
}

// An alias is registered with a description of the form "Alias for: <command
// line>" (or "Alternative name for: <command>"); that is the only place the
// target lives, so the description is parsed rather than the registry
// extended. Returns the command line after the prefix, or an empty string.
static std::string alias_target(const std::string &description) {
  static const char *prefixes[] = {"Alias for: ", "Alternative name for: "};
  for (const char *prefix : prefixes) {
    const std::size_t len = std::string(prefix).size();
    if (description.compare(0, len, prefix) == 0) return boost::algorithm::trim_copy(description.substr(len));
  }
  return "";
}

// What `<command> show-default` answers: the command's arguments with their
// default values, quoted and ready to paste. Empty when the command has no
// defaults, does not understand show-default, or fails.
static std::string show_default(const client::cli_handler_ptr &handler, const std::string &command) {
  try {
    nscapi::core_helper helper(handler->get_core(), handler->get_plugin_id());
    std::list<std::string> args;
    args.push_back("show-default");
    std::string response;
    if (!helper.simple_query(command, args, response) || response.empty()) return "";
    PB::Commands::QueryResponseMessage message;
    if (!message.ParseFromString(response)) return "";
    for (const PB::Commands::QueryResponseMessage::Response &payload : message.payload()) {
      if (payload.result() != PB::Common::ResultCode::OK) continue;
      for (const PB::Commands::QueryResponseMessage::Response::Line &l : payload.lines()) {
        const std::string line = boost::algorithm::trim_copy(l.message());
        if (!line.empty()) return line;
      }
    }
  } catch (...) {
  }
  return "";
}

// `keywords <query>`: the filter keywords (and filter functions) a check
// offers, with their descriptions - the same list the reference
// documentation prints under "Filter keywords", read from the help payload
// instead of the docs. For an alias the target's are shown, since those are
// the ones its filter expressions use.
static std::string render_keywords(const nscapi::core_wrapper *core, const std::string &query) {
  PB::Registry::RegistryResponseMessage response;
  create_registry_query(core, query, PB::Registry::ItemType::QUERY, response);
  std::vector<inventory_entry> entries;
  std::string error;
  if (!collect_entries(response, entries, error)) return error;
  if (entries.empty()) return "Command not found: " + query;

  std::string command = query;
  const inventory_entry *source = &entries.front();
  std::vector<inventory_entry> target_entries;
  const std::string target = alias_target(source->info().description());
  if (!target.empty()) {
    command = target.substr(0, target.find(' '));
    PB::Registry::RegistryResponseMessage target_response;
    create_registry_query(core, command, PB::Registry::ItemType::QUERY, target_response);
    std::string ignored;
    collect_entries(target_response, target_entries, ignored);
    if (!target_entries.empty()) source = &target_entries.front();
  }
  std::vector<table_row> rows;
  rows.push_back({"KEYWORD", "DESCRIPTION"});
  for (int i = 0; i < source->parameters().fields_size(); i++) {
    rows.push_back({source->parameters().fields(i).name(), source->parameters().fields(i).long_description()});
  }
  if (rows.size() == 1) return command + " has no filter keywords (it is not a filter based check)";
  std::string out = "Filter keywords of " + command;
  if (command != query) out += " (via " + query + ")";
  return out + ":\n" + render_table(rows, 2);
}

// `desc <query>`: what it is, and what it takes. For an alias the command it
// expands to is shown, and the parameters listed are the target's - the alias
// itself takes none - so the reader sees what can still be passed and what
// the alias has already fixed. The "Default:" line is the command as it would
// run with every default spelled out (what `<command> show-default` prints),
// which is the quickest way to see what a check does when called bare.
static std::string render_description(const client::cli_handler_ptr &handler, const inventory_entry &inv) {
  const nscapi::core_wrapper *core = handler->get_core();
  std::vector<table_row> header;
  header.push_back({"Command:", inv.name()});
  const std::string target = alias_target(inv.info().description());
  std::string parameters_of = inv.name();
  const inventory_entry *parameters_from = &inv;
  PB::Registry::RegistryResponseMessage target_response;
  std::vector<inventory_entry> target_entries;
  if (!target.empty()) {
    header.push_back({"Runs:", target});
    // The target command is the first word of the command line; the rest are
    // the arguments the alias fixes.
    const std::string target_command = target.substr(0, target.find(' '));
    create_registry_query(core, target_command, PB::Registry::ItemType::QUERY, target_response);
    std::string ignored;
    collect_entries(target_response, target_entries, ignored);
    if (!target_entries.empty()) {
      parameters_from = &target_entries.front();
      parameters_of = target_command;
      header.push_back({"Description:", target_entries.front().info().description()});
    }
  } else {
    header.push_back({"Description:", inv.info().description()});
  }
  // An alias is as experimental as what it runs, so either entry saying so is
  // enough - and `desc` is where a reader decides whether to depend on it.
  if (inv.info().experimental() || parameters_from->info().experimental()) {
    header.push_back({"Status:", "Experimental - options, keywords and output may still change"});
  }
  const std::string defaults = show_default(handler, parameters_of);
  if (!defaults.empty()) header.push_back({"Default:", parameters_of + " " + defaults});
  std::string out = render_table(header);

  // The rest of a multi-line description, below the header, as written.
  const std::string &description = parameters_from->info().description();
  const std::size_t newline = description.find('\n');
  if (newline != std::string::npos) {
    std::string rest = description.substr(newline + 1);
    boost::algorithm::trim(rest);
    if (!rest.empty()) out += "\n\n" + rest;
  }

  std::vector<table_row> rows;
  bool any_default = false;
  for (int i = 0; i < parameters_from->parameters().parameter_size(); i++) {
    const ::PB::Registry::ParameterDetail &p = parameters_from->parameters().parameter(i);
    if (!p.default_value().empty()) any_default = true;
  }
  for (int i = 0; i < parameters_from->parameters().parameter_size(); i++) {
    const ::PB::Registry::ParameterDetail &p = parameters_from->parameters().parameter(i);
    table_row row;
    row.push_back(p.name());
    if (any_default) row.push_back(p.default_value());
    row.push_back(p.long_description());
    rows.push_back(row);
  }
  out += "\n\nParameters";
  if (parameters_of != inv.name()) out += " (of " + parameters_of + ")";
  out += ":";
  if (rows.empty()) {
    out += "\n  (none)";
  } else {
    if (any_default) rows.insert(rows.begin(), table_row{"NAME", "DEFAULT", "DESCRIPTION"});
    out += "\n" + render_table(rows, 2);
  }
  return out;
}

// Every fact-set switch the loaded modules registered: a bool key in a section
// called `facts`, wherever it lives - the same rule the web UI's Facts page
// uses, so a module added later needs nothing here. One inventory query for
// what is registered (type, owner, default) and one for what is configured.
static std::vector<client::fact_set_switch> collect_fact_switches(const client::cli_handler_ptr &handler) {
  std::vector<client::fact_set_switch> sets;

  PB::Settings::SettingsRequestMessage inventory_request;
  PB::Settings::SettingsRequestMessage::Request *inventory = inventory_request.add_payload();
  inventory->mutable_inventory()->mutable_node()->set_path("");
  inventory->mutable_inventory()->set_recursive_fetch(true);
  inventory->mutable_inventory()->set_fetch_keys(true);
  inventory->set_plugin_id(handler->get_plugin_id());
  std::string inventory_body;
  handler->get_core()->settings_query(inventory_request.SerializeAsString(), inventory_body);
  PB::Settings::SettingsResponseMessage inventory_response;
  if (!inventory_response.ParseFromString(inventory_body) || inventory_response.payload_size() == 0) return sets;

  PB::Settings::SettingsRequestMessage values_request;
  PB::Settings::SettingsRequestMessage::Request *values = values_request.add_payload();
  values->mutable_query()->mutable_node()->set_path("");
  values->mutable_query()->set_recursive(true);
  values->mutable_query()->set_include_keys(true);
  // Only the switches are read, but the walk returns every key: keep the
  // secrets masked so they never sit in this process's memory in the clear.
  values->mutable_query()->set_redact_sensitive(true);
  values->set_plugin_id(handler->get_plugin_id());
  std::string values_body;
  handler->get_core()->settings_query(values_request.SerializeAsString(), values_body);
  PB::Settings::SettingsResponseMessage values_response;
  std::map<std::string, std::string> configured;
  if (values_response.ParseFromString(values_body) && values_response.payload_size() > 0 && values_response.payload(0).has_query()) {
    for (const PB::Settings::Node &node : values_response.payload(0).query().nodes()) {
      if (!node.value().empty()) configured[node.path() + "\n" + node.key()] = node.value();
    }
  }

  const std::string suffix = "/facts";
  for (const PB::Settings::SettingsResponseMessage::Response::Inventory &entry : inventory_response.payload(0).inventory()) {
    const std::string &path = entry.node().path();
    const std::string &key = entry.node().key();
    // Only the bools are switches: the core's own section also carries
    // `interval` and `max size`, which are settings about facts.
    if (key.empty() || entry.info().type() != "bool") continue;
    if (path.size() < suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
    // An unset key reads as its default, exactly as the module reads it.
    const std::map<std::string, std::string>::const_iterator it = configured.find(path + "\n" + key);
    const std::string value = boost::algorithm::to_lower_copy(it != configured.end() ? it->second : entry.info().default_value());
    client::fact_set_switch set;
    set.id = key;
    set.section = path;
    set.configured = value == "true" || value == "1";
    for (const std::string &plugin : entry.info().plugin()) {
      if (!set.producer.empty()) set.producer += ", ";
      set.producer += plugin;
    }
    sets.push_back(set);
  }
  return sets;
}

namespace client {

const std::vector<command_info> &builtin_commands() {
  // Ordered the way the help text should read: what to look at first, then the
  // things that change state.
  static const std::vector<command_info> commands = {
      {"help", "", "show this help"},
      {"exit", "", "leave the interactive prompt"},
      {"queries", "", "list all available queries"},
      {"commands", "", "list all available queries (alias for queries)"},
      {"aliases", "", "list all available query aliases"},
      {"alias", "", "list all available query aliases (alias for aliases)"},
      {"list", "", "list queries and aliases"},
      {"plugins", "[--all|--loaded|--unloaded]", "list plugins and whether they are loaded (loaded ones by default)"},
      {"modules", "[--all|--loaded|--unloaded]", "list plugins and whether they are loaded (alias for plugins)"},
      {"desc", "<query>", "describe a query and its parameters"},
      {"keywords", "<query>", "list the filter keywords of a query with their descriptions"},
      {"metrics", "[prefix]", "show the metrics collected so far"},
      {"facts", "[path|refresh|list]", "show the host inventory (facts), a subtree of it, collect it now, or list the fact sets"},
      {"discover", "[probe [module]]",
       "list the discovery probes the loaded modules answer, or run one now (nothing is kept); name the module when several answer it"},
      {"diagnostics", "[section]", "list the latest diagnostics tables (what a failed check is recorded with), or show one"},
      {"settings", "", "show the configured settings (keys set in the configuration, not every registered default)"},
      {"exec", "<module> [command] [args]", "run a module's command line, as nscp <module> ... does (exec CheckSystem --list --all)"},
      {"load", "<module>", "load a module now"},
      {"unload", "<module>", "unload a module now"},
      {"enable", "<module>", "enable a module in the configuration and save"},
      {"disable", "<module>", "disable a module in the configuration and save"},
      {"reload", "", "reload all modules"},
  };
  return commands;
}

static std::string render_help() {
  const std::string catch_all = "<any other command>";
  std::string::size_type width = catch_all.size();
  for (const command_info &c : builtin_commands()) {
    const std::string::size_type len = c.name.size() + (c.args.empty() ? 0 : c.args.size() + 1);
    if (len > width) width = len;
  }
  std::string help = "Commands:";
  for (const command_info &c : builtin_commands()) {
    const std::string usage = c.args.empty() ? c.name : c.name + " " + c.args;
    help += "\n\t" + usage + std::string(width - usage.size() + 2, ' ') + "- " + c.description;
  }
  help += "\n\t" + catch_all + std::string(width - catch_all.size() + 2, ' ') + "- run as a query";
  help += "\nQuoting: \"...\" takes backslash escapes (\\\" and \\\\); '...' takes its content literally, handy for paths:";
  help += "\n\tcheck_files path='C:\\Program Files\\app' \"filter=size > 1k\"";
  help += "\n\tA single quote only opens a string at the start of an argument or right after its first =, so filter=core='total' still works.";
  return help;
}

static std::vector<command_info> collect(const PB::Registry::RegistryResponseMessage &response_message) {
  std::vector<command_info> ret;
  for (const ::PB::Registry::RegistryResponseMessage::Response &pl : response_message.payload()) {
    for (const ::PB::Registry::RegistryResponseMessage_Response_Inventory &i : pl.inventory()) {
      command_info info;
      info.name = i.name();
      info.description = i.info().description();
      ret.push_back(info);
    }
  }
  return ret;
}

std::vector<command_info> cli_client::list_queries() const {
  PB::Registry::RegistryResponseMessage response_message;
  create_registry_query(handler->get_core(), "", PB::Registry::ItemType::QUERY, response_message);
  std::vector<command_info> ret = collect(response_message);
  // Aliases arrive under a separate inventory type but behave exactly like
  // queries at the prompt, so the caller gets one merged list.
  PB::Registry::RegistryResponseMessage alias_message;
  create_registry_query(handler->get_core(), "", PB::Registry::ItemType::QUERY_ALIAS, alias_message);
  const std::vector<command_info> aliases = collect(alias_message);
  ret.insert(ret.end(), aliases.begin(), aliases.end());
  return ret;
}

static bool metadata_flag(const ::PB::Registry::RegistryResponseMessage::Response::Inventory &inv, const std::string &key) {
  for (int i = 0; i < inv.info().metadata_size(); i++) {
    if (inv.info().metadata(i).key() == key) return inv.info().metadata(i).value() == "true";
  }
  return false;
}

static std::vector<module_info> collect_modules(const PB::Registry::RegistryResponseMessage &response_message) {
  std::vector<module_info> ret;
  for (const ::PB::Registry::RegistryResponseMessage::Response &pl : response_message.payload()) {
    for (const ::PB::Registry::RegistryResponseMessage_Response_Inventory &i : pl.inventory()) {
      module_info info;
      info.name = i.name();
      info.description = i.info().description();
      info.loaded = metadata_flag(i, "loaded");
      info.enabled = metadata_flag(i, "enabled");
      ret.push_back(info);
    }
  }
  return ret;
}

std::vector<module_info> cli_client::list_modules() const {
  PB::Registry::RegistryResponseMessage response_message;
  create_registry_query(handler->get_core(), "", PB::Registry::ItemType::MODULE, response_message);
  return collect_modules(response_message);
}

std::vector<module_info> cli_client::list_all_modules() const {
  PB::Registry::RegistryResponseMessage response_message;
  create_registry_query(handler->get_core(), "", PB::Registry::ItemType::MODULE, response_message, true);
  return collect_modules(response_message);
}

std::vector<std::string> cli_client::list_parameters(const std::string &query) const {
  std::vector<std::string> ret;
  if (query.empty()) return ret;
  PB::Registry::RegistryResponseMessage response_message;
  create_registry_query(handler->get_core(), query, PB::Registry::ItemType::QUERY, response_message);
  for (const ::PB::Registry::RegistryResponseMessage::Response &pl : response_message.payload()) {
    for (const ::PB::Registry::RegistryResponseMessage_Response_Inventory &i : pl.inventory()) {
      if (i.name() != query) continue;
      for (int p = 0; p < i.parameters().parameter_size(); p++) {
        ret.push_back(i.parameters().parameter(p).name());
      }
    }
  }
  return ret;
}

// Like list_parameters, but for the filter keywords - and following an alias
// to its target, since an alias declares none of its own and its filter
// expressions are written in the target's keywords. That is also where the
// names are hardest to remember, which is the case highlighting is for.
std::vector<std::string> cli_client::list_keywords(const std::string &query) const {
  std::vector<std::string> ret;
  if (query.empty()) return ret;
  const nscapi::core_wrapper *core = handler->get_core();
  std::string command = query;
  for (int hop = 0; hop < 2; hop++) {
    PB::Registry::RegistryResponseMessage response_message;
    create_registry_query(core, command, PB::Registry::ItemType::QUERY, response_message);
    std::string target;
    for (const ::PB::Registry::RegistryResponseMessage::Response &pl : response_message.payload()) {
      for (const ::PB::Registry::RegistryResponseMessage_Response_Inventory &i : pl.inventory()) {
        if (i.name() != command) continue;
        for (int f = 0; f < i.parameters().fields_size(); f++) {
          ret.push_back(i.parameters().fields(f).name());
        }
        if (target.empty()) target = alias_target(i.info().description());
      }
    }
    // An alias has no fields of its own, so only follow it when that is what
    // we found; a target that is itself an alias is not something the registry
    // produces, hence the single hop.
    if (!ret.empty() || target.empty()) break;
    command = target.substr(0, target.find(' '));
  }
  return ret;
}

void cli_client::handle_command(const std::string &command) {
  if (is_verb(command, "plugins") || is_verb(command, "modules")) {
    std::list<std::string> args;
    str::utils::parse_prompt_command(command, args);
    args.pop_front();
    // Loaded only unless asked otherwise: that is the answer the core already
    // has, and the one anyone wants when they are checking what is running.
    module_filter filter = module_filter::loaded;
    for (const std::string &arg : args) {
      const std::string flag = arg.compare(0, 2, "--") == 0 ? arg.substr(2) : arg;
      if (flag == "all") {
        filter = module_filter::all;
      } else if (flag == "loaded") {
        filter = module_filter::loaded;
      } else if (flag == "unloaded") {
        filter = module_filter::unloaded;
      } else {
        handler->output_message("Unknown option: " + arg + "\nUsage: plugins [--all|--loaded|--unloaded]");
        return;
      }
    }
    handler->output_message(render_modules(handler->get_core(), filter));
  } else if (command == "help") {
    handler->output_message(render_help());
  } else if (command == "reload") {
    if (!handler->get_core()->reload("delayed,service")) {
      NSC_LOG_ERROR("Failed to reload modules");
    }
  } else if (command.size() > 6 && command.substr(0, 6) == "enable") {
    std::string name = command.substr(7);
    bool has_errors = false;
    {
      PB::Settings::SettingsRequestMessage srm;
      PB::Settings::SettingsRequestMessage::Request *r = srm.add_payload();
      r->mutable_update()->mutable_node()->set_path("/modules");
      r->mutable_update()->mutable_node()->set_key(name);
      r->mutable_update()->mutable_node()->set_value("enabled");
      r->set_plugin_id(handler->get_plugin_id());
      std::string response;
      handler->get_core()->settings_query(srm.SerializeAsString(), response);
      PB::Settings::SettingsResponseMessage response_message;
      response_message.ParseFromString(response);
      for (int i = 0; i < response_message.payload_size(); i++) {
        if (response_message.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
          handler->output_message("Failed to load module: " + response_message.payload(i).result().message());
          has_errors = true;
        }
      }
    }
    {
      PB::Settings::SettingsRequestMessage srm;
      PB::Settings::SettingsRequestMessage::Request *r = srm.add_payload();
      r->mutable_control()->set_command(PB::Settings::Command::SAVE);
      r->set_plugin_id(handler->get_plugin_id());
      std::string response;
      handler->get_core()->settings_query(srm.SerializeAsString(), response);
      PB::Settings::SettingsResponseMessage response_message;
      response_message.ParseFromString(response);
      for (int i = 0; i < response_message.payload_size(); i++) {
        if (response_message.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
          handler->output_message("Failed to load module: " + response_message.payload(i).result().message());
          has_errors = true;
        }
      }
    }
    if (!has_errors) handler->output_message(name + " enabled successfully...");
  } else if (command.size() > 7 && command.substr(0, 7) == "disable") {
    std::string name = command.substr(8);
    bool has_errors = false;
    {
      PB::Settings::SettingsRequestMessage srm;
      PB::Settings::SettingsRequestMessage::Request *r = srm.add_payload();
      r->mutable_update()->mutable_node()->set_path("/modules");
      r->mutable_update()->mutable_node()->set_key(name);
      r->mutable_update()->mutable_node()->set_value("disabled");
      r->set_plugin_id(handler->get_plugin_id());
      std::string response;
      handler->get_core()->settings_query(srm.SerializeAsString(), response);
      PB::Settings::SettingsResponseMessage response_message;
      response_message.ParseFromString(response);
      for (int i = 0; i < response_message.payload_size(); i++) {
        if (response_message.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
          handler->output_message("Failed to load module: " + response_message.payload(i).result().message());
          has_errors = true;
        }
      }
    }
    {
      PB::Settings::SettingsRequestMessage srm;
      PB::Settings::SettingsRequestMessage::Request *r = srm.add_payload();
      r->mutable_control()->set_command(PB::Settings::Command::SAVE);
      r->set_plugin_id(handler->get_plugin_id());
      std::string response;
      handler->get_core()->settings_query(srm.SerializeAsString(), response);
      PB::Settings::SettingsResponseMessage response_message;
      response_message.ParseFromString(response);
      for (int i = 0; i < response_message.payload_size(); i++) {
        if (response_message.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
          handler->output_message("Failed to load module: " + response_message.payload(i).result().message());
          has_errors = true;
        }
      }
    }
    if (!has_errors) handler->output_message(name + " disabled successfully...");
  } else if (command.size() > 4 && command.substr(0, 4) == "load") {
    PB::Registry::RegistryRequestMessage rrm;
    PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();
    std::string name = command.substr(5);
    payload->mutable_control()->set_type(PB::Registry::ItemType::MODULE);
    payload->mutable_control()->set_command(PB::Registry::Command::LOAD);
    payload->mutable_control()->set_name(name);
    std::string pb_response, json_response;
    handler->get_core()->registry_query(rrm.SerializeAsString(), pb_response);
    PB::Registry::RegistryResponseMessage response_message;
    response_message.ParseFromString(pb_response);
    bool has_errors = false;
    for (int i = 0; i < response_message.payload_size(); i++) {
      if (response_message.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
        handler->output_message("Failed to load module: " + response_message.payload(i).result().message());
        has_errors = true;
      }
    }
    if (!has_errors) handler->output_message(name + " loaded successfully...");
  } else if (command.size() > 6 && command.substr(0, 6) == "unload") {
    PB::Registry::RegistryRequestMessage rrm;
    PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();
    std::string name = command.substr(7);
    payload->mutable_control()->set_type(PB::Registry::ItemType::MODULE);
    payload->mutable_control()->set_command(PB::Registry::Command::UNLOAD);
    payload->mutable_control()->set_name(name);
    std::string pb_response, json_response;
    handler->get_core()->registry_query(rrm.SerializeAsString(), pb_response);
    PB::Registry::RegistryResponseMessage response_message;
    response_message.ParseFromString(pb_response);
    bool has_errors = false;
    for (int i = 0; i < response_message.payload_size(); i++) {
      if (response_message.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
        handler->output_message("Failed to unload module: " + response_message.payload(i).result().message());
        has_errors = true;
      }
    }
    if (!has_errors) handler->output_message(name + " unloaded successfully...");
  } else if (command == "queries" || command == "commands") {
    PB::Registry::RegistryResponseMessage response_message;
    create_registry_query(handler->get_core(), "", PB::Registry::ItemType::QUERY, response_message);
    handler->output_message(render_inventory({response_message}));
  } else if (command == "aliases" || command == "alias") {
    PB::Registry::RegistryResponseMessage response_message;
    create_registry_query(handler->get_core(), "", PB::Registry::ItemType::QUERY_ALIAS, response_message);
    handler->output_message(render_inventory({response_message}));
  } else if (command.size() > 5 && command.substr(0, 4) == "desc") {
    const std::string name = boost::algorithm::trim_copy(command.substr(5));
    PB::Registry::RegistryResponseMessage response_message;
    create_registry_query(handler->get_core(), name, PB::Registry::ItemType::QUERY, response_message);
    std::vector<inventory_entry> entries;
    std::string error;
    if (!collect_entries(response_message, entries, error)) {
      handler->output_message(error);
    } else if (entries.empty()) {
      handler->output_message("Command not found: " + name);
    } else {
      handler->output_message(render_description(handler, entries.front()));
    }
  } else if (command == "keywords" || (command.size() > 9 && command.substr(0, 9) == "keywords ")) {
    const std::string query = command.size() > 9 ? boost::algorithm::trim_copy(command.substr(9)) : std::string();
    if (query.empty()) {
      handler->output_message("Usage: keywords <query>");
    } else {
      handler->output_message(render_keywords(handler->get_core(), query));
    }
  } else if (command == "list") {
    // Both, in one table, so the columns line up across the two kinds.
    PB::Registry::RegistryResponseMessage queries, aliases;
    create_registry_query(handler->get_core(), "", PB::Registry::ItemType::QUERY, queries);
    create_registry_query(handler->get_core(), "", PB::Registry::ItemType::QUERY_ALIAS, aliases);
    handler->output_message(render_inventory({queries, aliases}));
  } else if (is_verb(command, "facts")) {
    const std::string argument = boost::algorithm::trim_copy(command.substr(5));
    if (argument == "list") {
      handler->output_message(client::render_fact_sets(collect_fact_switches(handler), handler->get_core()->get_facts()));
    } else if (argument == "refresh") {
      // A manual round: every producer collects now, which is the point of
      // asking for it, so this is the one facts verb that costs something.
      if (!handler->get_core()->refresh_facts()) {
        handler->output_message("Could not refresh the inventory (see the log); showing what the core has.");
      }
      handler->output_message(client::render_facts(handler->get_core()->get_facts(), ""));
    } else {
      // Anything else is a dotted path into the document; empty is all of it.
      handler->output_message(client::render_facts(handler->get_core()->get_facts(argument), argument));
    }
  } else if (is_verb(command, "discover")) {
    // Bare: what can be asked. With a name: run that probe now. Unlike facts,
    // nothing is stored - the answer is printed and gone.
    // `discover <probe> [module]`: the module (its alias, or its name) only
    // matters when several answer the probe, and is refused rather than
    // guessed when it is needed and missing.
    std::list<std::string> words;
    str::utils::parse_prompt_command(boost::algorithm::trim_copy(command.substr(8)), words);
    const std::string probe = words.empty() ? std::string() : words.front();
    const std::string module = words.size() > 1 ? *std::next(words.begin()) : std::string();
    if (probe.empty()) {
      handler->output_message(client::render_discovery_list(handler->get_core()->list_discovery()));
    } else if (words.size() > 2) {
      handler->output_message("Usage: discover [probe [module]]");
    } else {
      handler->output_message(client::render_discovery_run(handler->get_core()->run_discovery(probe, module), probe));
    }
  } else if (is_verb(command, "diagnostics")) {
    // What the last diagnostics round left; asking never collects.
    const std::string section = boost::algorithm::trim_copy(command.substr(11));
    handler->output_message(client::render_diagnostics(handler->get_core()->get_diagnostics(section), section));
  } else if (command.size() >= 7 && command.substr(0, 7) == "metrics") {
    for (const metrics::metrics_store::values_map::value_type &v : metrics_store.get(command.substr(7))) {
      handler->output_message(v.first + "=" + v.second);
    }
  } else if (command == "exec" || (command.size() > 5 && command.substr(0, 5) == "exec ")) {
    try {
      std::list<std::string> args;
      str::utils::parse_prompt_command(command, args);
      if (args.size() < 2) {
        handler->output_message("Usage: exec <module> [command] [args]  (e.g. exec CheckSystem --list --all, exec CheckExternalScripts help)");
        return;
      }
      args.pop_front();
      const std::string target = args.front();
      args.pop_front();
      // The word after the module is its command only when it looks like one.
      // A module's options are dashed (`exec CheckSystem --list SQL --all`
      // is what `nscp sys --list SQL --all` sends), and the modules take an
      // empty command as "the default one"; promoting `--list` to the command
      // made every module refuse the call.
      std::string cmd;
      if (!args.empty() && args.front().compare(0, 1, "-") != 0) {
        cmd = args.front();
        args.pop_front();
      }
      std::list<std::string> result;
      nscapi::core_helper helper(handler->get_core(), handler->get_plugin_id());
      helper.exec_simple_command(target, cmd, args, result);
      if (result.empty()) {
        // The core has already logged "Failed to execute command on X" if
        // the module declined; that line says nothing about what to do.
        handler->output_message(target + " did not answer" + (cmd.empty() ? "" : " the command '" + cmd + "'") + ". Try `exec " + target +
                                " help` to see what it accepts, or `exec " + target + " --help`.");
      }
      for (const std::string &s : result) handler->output_message(s);
    } catch (const std::exception &e) {
      handler->output_message("Exception: " + utf8::utf8_from_native(e.what()));
    } catch (...) {
      handler->output_message("Unknown exception");
    }
  } else if (command.size() >= 8 && command.substr(0, 8) == "settings") {
    namespace pf = nscapi::protobuf::functions;

    pf::settings_query q(handler->get_plugin_id());
    // Walk the settings store rather than the registry: the registry lists
    // every key any loaded module has declared, almost all of them unset,
    // which buried the handful of lines that are actually configured.
    // Sensitive keys come back as "***": this dump ends up in tickets and
    // chat windows, and the file is right there for anyone who needs the
    // real value.
    q.list_configured("/", true, true);

    handler->get_core()->settings_query(q.request(), q.response());
    if (!q.validate_response()) {
      handler->output_message("ERROR: " + q.get_response_error());
    } else {
      std::string out;
      for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
        // Section entries come back too; only keys are worth a line.
        if (val.key().empty()) continue;
        if (!out.empty()) out += "\n";
        out += val.path() + "/" + val.key() + "=" + val.get_string();
      }
      handler->output_message(out.empty() ? "Nothing configured" : out);
    }
  } else if (!command.empty()) {
    try {
      std::list<std::string> args;
      str::utils::parse_prompt_command(command, args);
      if (args.empty()) {
        handler->output_message("Empty command");
        return;
      }
      std::string cmd = args.front();
      args.pop_front();
      nscapi::core_helper helper(handler->get_core(), handler->get_plugin_id());
      std::string response;
      if (!helper.simple_query(cmd, args, response)) {
        NSC_LOG_ERROR("Failed to execute command: " + cmd);
      }
      if (!response.empty()) {
        try {
          PB::Commands::QueryResponseMessage message;
          message.ParseFromString(response);

          for (const PB::Commands::QueryResponseMessage::Response &payload : message.payload()) {
            for (const PB::Commands::QueryResponseMessage::Response::Line &l : payload.lines()) {
              handler->output_message(nscapi::plugin_helper::translateReturn(payload.result()) + ": " + l.message());
              const std::string perf = nscapi::protobuf::functions::build_performance_data(l, nscapi::protobuf::functions::no_truncation);
              // Most checks return none, and a bare "Performance data:" line
              // after every result is just noise at the prompt.
              if (!perf.empty()) handler->output_message(" Performance data: " + perf);
            }
          }
        } catch (std::exception &e) {
          handler->output_message("Failed to extract return message: " + utf8::utf8_from_native(e.what()));
        }
      }
    } catch (const std::exception &e) {
      handler->output_message("Exception: " + utf8::utf8_from_native(e.what()));
    } catch (...) {
      handler->output_message("Unknown exception");
    }
  }
}

void cli_client::push_metrics(const PB::Metrics::MetricsMessage &response) { metrics_store.set(response); }

}  // namespace client