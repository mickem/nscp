// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "PrometheusExporters.h"

#include <algorithm>
#include <boost/json.hpp>
#include <boost/program_options.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <sstream>
#include <str/utf8.hpp>

#include "check_exporter.hpp"

namespace sh = nscapi::settings_helper;
namespace json = boost::json;

namespace {
const char *const kModuleName = "PrometheusExporters";
// Where the exporters are configured when the module is loaded without an
// alias of its own. The section in use is targets_path_, which loadModuleEx
// resolves from the alias: nothing else may assume this one.
const char *const kDefaultTargetsPath = "/settings/exporters/targets";
const int kDefaultTimeout = 10;
const int kMaxTimeout = 300;

// A header value the web server will write as it is: no control characters,
// and not longer than any real Content-Type.
std::string header_safe(const std::string &value) {
  std::string out;
  for (const char c : value) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 0x20 && u < 0x7f) out.push_back(c);
  }
  if (out.size() > 200) out.resize(200);
  return out;
}

// What `scrape --with-headers` answers: a status and a content type ahead of
// the body, for the web server to turn back into an HTTP response.
std::string framed(const int status, const std::string &content_type, const std::string &body) {
  std::string out = "Status: " + std::to_string(status) + "\n";
  if (!content_type.empty()) out += "Content-Type: " + header_safe(content_type) + "\n";
  out += "\n";
  out += body;
  return out;
}
}  // namespace

namespace exporters {
void target_object::read(nscapi::settings_helper::settings_impl_interface_ptr proxy, bool oneliner, bool is_sample) {
  parent::read(proxy, oneliner, is_sample);
  // `name = http://127.0.0.1:9100/metrics` in the targets section itself: an
  // exporter needs nothing but its address.
  if (oneliner) {
    url = get_value();
    return;
  }

  nscapi::settings_helper::settings_registry settings(proxy);
  nscapi::settings_helper::path_extension root_path = settings.path(get_path());
  if (is_sample) root_path.set_sample();

  // clang-format off
  root_path.add_key()
    .add_string("url", sh::string_key(&url), "METRICS URL",
      "Where the exporter serves its metrics, for example http://127.0.0.1:9100/metrics. Plain http only: the exporter is expected to listen "
      "on the loopback interface, and a scraper reaches it through the agent's web server, which adds the TLS, the login and the allowed hosts. "
      "The agent does not start the exporter: it runs as a service of its own.")
    .add_int("timeout", sh::int_key(&timeout, kDefaultTimeout), "SCRAPE TIMEOUT",
      "How many seconds a scrape waits for the exporter to connect and for each read of its answer, 1 to 300.", true)
    ;
  // clang-format on

  settings.register_all();
  settings.notify();
}
}  // namespace exporters

PrometheusExporters::PrometheusExporters() : targets_path_(kDefaultTargetsPath), scrape_(&exporters::scrape_http) {}

PrometheusExporters::~PrometheusExporters() {}

std::vector<exporters::target_config> PrometheusExporters::targets() const {
  const boost::mutex::scoped_lock lock(mutex_);
  return active_;
}

bool PrometheusExporters::find(const std::string &name, exporters::target_config &out) const {
  const boost::mutex::scoped_lock lock(mutex_);
  for (const exporters::target_config &t : active_) {
    if (t.name == name) {
      out = t;
      return true;
    }
  }
  return false;
}
void PrometheusExporters::add_target(const std::string &key, const std::string &value) {
  try {
    targets_.add(nscapi::settings_proxy::create(get_id(), get_core()), key, value);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add exporter: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add exporter: " + key);
  }
}

std::string PrometheusExporters::targets_path() const {
  const boost::mutex::scoped_lock lock(mutex_);
  return targets_path_;
}

std::vector<exporters::target_config> PrometheusExporters::read_targets(const std::string &targets_path) {
  std::vector<exporters::target_config> out;
  for (const auto &o : targets_.get_object_list()) {
    exporters::target_config t;
    t.name = o->get_alias();
    // The object framework's own parent of every object, not an exporter.
    if (t.name == "default") continue;
    const std::string where = targets_path + "/" + t.name;
    if (!exporters::valid_name(t.name)) {
      NSC_LOG_ERROR("Ignoring exporter '" + t.name + "' (" + where + "): a name is letters, digits, '-' and '_', at most 64 of them.");
      continue;
    }
    t.url = o->url;
    exporters::endpoint endpoint;
    std::string error;
    // One whose url cannot be used stays in the list: check_exporter then
    // reports it as down with this reason, and a scrape of it is a 502. Left
    // out, it would be a 404 that nothing in monitoring points at.
    if (!exporters::parse_url(t.url, endpoint, error)) {
      NSC_LOG_ERROR("Exporter '" + t.name + "' (" + where + ") cannot be read: " + error + ".");
    }
    t.timeout = std::min(std::max(o->timeout, 1), kMaxTimeout);
    out.push_back(t);
  }
  // The map the objects live in has no order; the list and the check do.
  std::sort(out.begin(), out.end(), [](const exporters::target_config &a, const exporters::target_config &b) { return a.name < b.name; });
  return out;
}

bool PrometheusExporters::loadModuleEx(std::string alias, const NSCAPI::moduleLoadMode) {
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "exporters");

    // A settings reload re-enters here on the live module: the callback below
    // appends, so the list is emptied first.
    targets_.clear();
    // cli_list and cli_add read these from whatever thread runs the verb.
    const std::string targets_path = settings.alias().get_settings_path("targets");
    {
      const boost::mutex::scoped_lock lock(mutex_);
      targets_path_ = targets_path;
      aliased_ = !alias.empty();
    }
    targets_.set_path(targets_path);

    // clang-format off
    settings.alias().add_path_to_settings()
      ("Prometheus exporters", "Exporters the agent serves through its web server, at /api/v2/exporters/<name>/metrics.")
      ("targets", sh::fun_values_path([this] (auto key, auto value) { this->add_target(key, value); }),
        "Exporters", "One line per exporter, `<name> = <url>`, named as it appears in the URL: /api/v2/exporters/<name>/metrics. An exporter "
        "that needs a timeout of its own gets a section instead.",
        "EXPORTER", "For more configuration options add a dedicated section")
      ;
    // clang-format on

    settings.register_all();
    settings.notify();

    targets_.add_samples(nscapi::settings_proxy::create(get_id(), get_core()));

    std::vector<exporters::target_config> read = read_targets(targets_path);
    const boost::mutex::scoped_lock lock(mutex_);
    active_.swap(read);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading: ");
    return false;
  }
  return true;
}

bool PrometheusExporters::unloadModule() { return true; }

void PrometheusExporters::check_exporter(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  exporters::check_exporter(targets(), scrape_, request, response);
}

std::string PrometheusExporters::read_setting(const std::string &path, const std::string &key) {
  nscapi::protobuf::functions::settings_query q(get_id());
  q.get(path, key, "");
  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) return "";
  for (const nscapi::protobuf::functions::settings_query::key_values &val : q.get_query_key_response()) {
    if (val.matches(path, key)) return val.get_string();
  }
  return "";
}

bool PrometheusExporters::cli_list(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;
  bool as_json = false;
  // clang-format off
  desc.add_options()
      ("help", "Show help.")
      ("json", po::bool_switch(&as_json), "Answer as JSON, as the web server does for GET /api/v2/exporters.")
      ;
  // clang-format on
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      pf::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
  const std::vector<exporters::target_config> list = targets();
  if (as_json) {
    json::array out;
    for (const exporters::target_config &t : list) {
      json::object o;
      o["name"] = t.name;
      o["url"] = t.url;
      o["timeout"] = t.timeout;
      o["metrics"] = "/api/v2/exporters/" + t.name + "/metrics";
      out.push_back(o);
    }
    pf::set_response_good(*response, json::serialize(out));
    return true;
  }
  std::stringstream out;
  if (list.empty()) {
    out << "No exporters are configured. Add one with `nscp exporters add --preset node` (or --preset windows), or a line under " << targets_path() << "."
        << std::endl;
  }
  for (const exporters::target_config &t : list) out << t.name << ": " << t.url << std::endl;
  pf::set_response_good(*response, out.str());
  return true;
}

bool PrometheusExporters::cli_scrape(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;
  std::string name, accept;
  bool with_headers = false;
  // clang-format off
  desc.add_options()
      ("help", "Show help.")
      ("name", po::value<std::string>(&name), "The exporter to fetch, as it is named in the settings.")
      ("accept", po::value<std::string>(&accept),
       "The Accept header to send the exporter, which is what picks OpenMetrics or the Prometheus text format. The default is what Prometheus sends.")
      ("with-headers", po::bool_switch(&with_headers),
       "Answer with a `Status:` and a `Content-Type:` line and an empty line ahead of the body, and answer a failure the same way rather than "
       "as an error. What the web server asks for.")
      ;
  // clang-format on
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      pf::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
  const auto fail = [&](const int status, const std::string &message) {
    if (with_headers) {
      pf::set_response_good(*response, framed(status, "text/plain; charset=utf-8", message + "\n"));
    } else {
      pf::set_response_bad(*response, message);
    }
    return true;
  };
  if (name.empty()) return fail(400, "Which exporter? Use --name <name>.");
  exporters::target_config target;
  // The name is looked up, never used to build anything: what is fetched is
  // the url the configuration holds for it.
  if (!exporters::valid_name(name) || !find(name, target)) return fail(404, "No exporter named '" + name + "' is configured.");
  const exporters::scrape_result result = scrape_(target, accept);
  if (!result.ok) {
    // The reason names the host and port the exporter is read from, which a
    // caller of the web server who may only scrape is not otherwise told. It
    // goes to the log and to check_exporter; the scraper gets the fact.
    if (with_headers) {
      NSC_DEBUG_MSG("Exporter '" + name + "' could not be read: " + result.error);
      return fail(502, "Exporter '" + name + "' could not be read. check_exporter and the agent's debug log say why.");
    }
    return fail(502, "Exporter '" + name + "' could not be read: " + result.error);
  }
  pf::set_response_good(*response, with_headers ? framed(200, result.content_type, result.body) : result.body);
  return true;
}

bool PrometheusExporters::cli_add(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;
  std::string preset_name, name, url;
  int timeout = 0;

  std::string preset_help = "Use the address a well-known exporter listens on:";
  for (const exporters::preset &p : exporters::presets()) {
    preset_help += std::string(" `") + p.name + "` (" + p.description + ", " + p.url + ")";
  }
  preset_help += ". The exporter itself is not part of NSClient++ and the agent does not start it: install it from its own project, as a service.";
  // clang-format off
  desc.add_options()
      ("help", "Show help.")
      ("preset", po::value<std::string>(&preset_name), preset_help.c_str())
      ("name", po::value<std::string>(&name),
       "The exporter's name: its key under the module's targets (/settings/exporters/targets unless the module has an alias) and the <name> of "
       "/api/v2/exporters/<name>/metrics. Letters, digits, '-' and '_'. Defaults to the preset's name.")
      ("url", po::value<std::string>(&url), "Where the exporter serves its metrics, for example http://127.0.0.1:9100/metrics.")
      ("timeout", po::value<int>(&timeout), "Seconds a scrape waits for the exporter, 1 to 300. The default is 10.")
      ;
  // clang-format on
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      pf::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }

  if (!preset_name.empty()) {
    const exporters::preset *preset = exporters::find_preset(preset_name);
    if (preset == nullptr) {
      std::string known;
      for (const exporters::preset &p : exporters::presets()) known += (known.empty() ? "" : ", ") + std::string(p.name);
      pf::set_response_bad(*response, "There is no preset '" + preset_name + "'. The presets are: " + known + ".");
      return true;
    }
    if (name.empty()) name = preset->name;
    if (url.empty()) url = preset->url;
  }
  if (name.empty() || url.empty()) {
    pf::set_response_bad(*response, "Give a --preset, or a --name and a --url.\n" + nscapi::program_options::help(desc));
    return true;
  }
  if (!exporters::valid_name(name) || name == "default") {
    pf::set_response_bad(*response, "--name: use letters, digits, '-' and '_' (at most 64), and not 'default'.");
    return true;
  }
  exporters::endpoint endpoint;
  std::string error;
  if (!exporters::parse_url(url, endpoint, error)) {
    pf::set_response_bad(*response, "--url: " + error + ".");
    return true;
  }
  if (vm.count("timeout") && (timeout < 1 || timeout > kMaxTimeout)) {
    pf::set_response_bad(*response, "--timeout: 1 to " + std::to_string(kMaxTimeout) + " seconds.");
    return true;
  }

  // An exporter is one line, `<name> = <url>`, and a section of its own only
  // when it has a timeout. Whichever it is, it is only ever one of them.
  const std::string targets_path = this->targets_path();
  const bool aliased = [this]() {
    const boost::mutex::scoped_lock lock(mutex_);
    return aliased_;
  }();
  const std::string section = targets_path + "/" + name;
  const bool has_section = !read_setting(section, "url").empty();
  const bool has_line = !read_setting(targets_path, name).empty();
  const bool existed = has_section || has_line;
  const bool as_section = has_section || vm.count("timeout") > 0;
  // Under an alias the module is loaded by that alias' own line in /modules;
  // enabling it by name as well would load a second instance beside it.
  const bool was_enabled = aliased || [this]() {
    const std::string value = read_setting("/modules", kModuleName);
    return value == "enabled" || value == "1" || value == "true";
  }();

  pf::settings_query s(get_id());
  if (as_section) {
    s.set(section, "url", url);
    if (has_line) s.erase(targets_path, name);
  } else {
    s.set(targets_path, name, url);
  }
  if (vm.count("timeout")) s.set(section, "timeout", std::to_string(timeout));
  if (!was_enabled) s.set("/modules", kModuleName, "enabled");
  s.save();
  get_core()->settings_query(s.request(), s.response());
  if (!s.validate_response()) {
    pf::set_response_bad(*response, s.get_response_error());
    return true;
  }

  std::stringstream out;
  out << (existed ? "Updated" : "Added") << " exporter '" << name << "' (" << (as_section ? section : targets_path) << ")." << std::endl;
  out << "  url: " << url << std::endl;
  out << "  the agent does not start it: it serves what answers on that url." << std::endl;
  if (!was_enabled) out << "Enabled the PrometheusExporters module." << std::endl;
  const std::string web = read_setting("/modules", "WEBServer");
  if (web != "enabled" && web != "1" && web != "true") {
    out << "WARNING: the WEBServer module is not enabled, and it is what serves the exporter. Set it up with `nscp web install`." << std::endl;
  }
  out << "It is served at /api/v2/exporters/" << name
      << "/metrics on the agent's web server, to a user whose role holds the `exporters.get` grant. The built-in `metrics` and `monitoring` roles "
         "of a new installation hold it; add it to the roles of an existing one under /settings/WEB/server/roles."
      << std::endl;
  // A module that was not loaded is only loaded by a restart; one that is
  // picks its exporters up again at a settings reload.
  out << (was_enabled ? "It takes effect at the next settings reload, or restart, of NSClient++." : "Restart NSClient++ for the change to take effect.");
  pf::set_response_good(*response, out.str());
  return true;
}
