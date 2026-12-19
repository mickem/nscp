// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <algorithm>
#include <boost/json.hpp>
#include <cctype>
#include <chrono>
#include <discovery/setup.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <set>
#include <thread>

namespace json = boost::json;
namespace ts = target_settings;

namespace discovery_setup {

namespace {

const char *const alias_path = "/settings/check helpers/alias";
const char *const schedules_path = "/settings/scheduler/schedules";
const char *const default_interval = "5m";

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string trim(const std::string &s) {
  std::size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::vector<std::string> split(const std::string &list) {
  std::vector<std::string> out;
  std::string rest = list;
  while (true) {
    const std::size_t comma = rest.find(',');
    const std::string item = trim(rest.substr(0, comma));
    if (!item.empty()) out.push_back(item);
    if (comma == std::string::npos) break;
    rest = rest.substr(comma + 1);
  }
  return out;
}

// True when `allowed_hosts` lets nothing but the local machine connect: the
// shipped default, and never what a monitoring server on another host needs.
bool loopback_only(const std::string &allowed_hosts) {
  const std::vector<std::string> hosts = split(allowed_hosts);
  for (const std::string &h : hosts) {
    if (h != "127.0.0.1" && h != "::1" && h != "localhost") return false;
  }
  return !hosts.empty();
}

// How the configuration spells "this module is loaded".
bool enables(const std::string &value) {
  const std::string v = lower(trim(value));
  return v == "enabled" || v == "1" || v == "true";
}

question ask(const std::string &id, const std::string &title, const std::string &fallback = "", const std::string &path = "", const std::string &key = "") {
  question q;
  q.id = id;
  q.title = title;
  q.fallback = fallback;
  q.path = path;
  q.key = key;
  return q;
}
question required(question q) {
  q.required = true;
  return q;
}
question secret(question q) {
  q.secret = true;
  return q;
}

target make_target(const std::string &id, const std::string &name, const std::vector<std::string> &modules, const std::vector<question> &questions,
                   const delivery how, const std::string &channel, const std::string &becomes) {
  target t;
  t.id = id;
  t.name = name;
  t.modules = modules;
  t.questions = questions;
  t.how = how;
  t.channel = channel;
  t.becomes = becomes;
  return t;
}

const question hostname_question(const std::string &client_path) {
  return ask("hostname", "The name the monitoring system knows this host by (auto: the computer name)", "", client_path, "hostname");
}

// The answers a plan works from, and which of them were read back from the
// configuration rather than given.
struct resolved {
  std::map<std::string, std::string> values;
  std::set<std::string> kept;
  const std::string &operator[](const std::string &id) const {
    static const std::string none;
    const std::map<std::string, std::string>::const_iterator it = values.find(id);
    return it == values.end() ? none : it->second;
  }
};

bool current(const host &on, const std::string &path, const std::string &key, std::string &value) {
  return on.current && on.current(path, key, value) && !value.empty();
}

std::string current_or(const host &on, const std::string &path, const std::string &key, const std::string &fallback) {
  std::string value;
  return current(on, path, key, value) ? value : fallback;
}

resolved resolve(const target &to, const std::map<std::string, std::string> &answers, const host &on) {
  for (const std::pair<const std::string, std::string> &a : answers) {
    bool known = false;
    for (const question &q : to.questions) known = known || q.id == a.first;
    if (known) continue;
    std::string ids;
    for (const question &q : to.questions) ids += (ids.empty() ? "" : ", ") + q.id;
    throw setup_error("The target " + to.id + " has no setting called " + a.first + ". It takes: " + ids);
  }
  resolved out;
  std::string missing;
  for (const question &q : to.questions) {
    const std::map<std::string, std::string>::const_iterator given = answers.find(q.id);
    std::string value;
    if (given != answers.end() && !trim(given->second).empty()) {
      value = trim(given->second);
    } else if (!q.path.empty() && current(on, q.path, q.key, value)) {
      out.kept.insert(q.id);
    } else {
      value = q.fallback;
    }
    if (value.empty() && q.required) missing += "\n  --set " + q.id + "=<" + q.title + ">";
    out.values[q.id] = value;
  }
  if (!missing.empty()) throw setup_error("The target " + to.id + " needs more to go on:" + missing);
  return out;
}

// The settings a target needs for these answers, with anything worth saying
// about them.
ts::settings settings_for(const target &to, resolved &a, const host &on, std::vector<std::string> &notes) {
  if (to.id == "nrpe") {
    const std::string tls = lower(a["tls"]);
    if (tls != "certificate" && tls != "encrypted" && tls != "legacy") {
      throw setup_error("tls is one of certificate (callers present a certificate the CA signed), encrypted (TLS, callers not verified) or legacy "
                        "(old check_nrpe, no certificates); got: " +
                        a["tls"]);
    }
    if (tls == "certificate" && a["ca"].empty()) {
      throw setup_error("tls=certificate needs the CA the callers' certificates are issued from: --set ca=<file>, or --set tls=encrypted to verify nobody");
    }
    ts::nrpe_server o;
    o.allowed_hosts = a["allowed-hosts"];
    o.port = a["port"];
    o.insecure = tls == "legacy";
    o.verify = tls == "certificate" ? "peer-cert" : "none";
    o.ca = tls == "certificate" ? a["ca"] : "";
    // What the wizard does not ask about stays as the configuration has it.
    o.certificate = current_or(on, ts::nrpe_server_path, "certificate", o.certificate);
    o.certificate_key = current_or(on, ts::nrpe_server_path, "certificate key", "");
    o.payload_length = current_or(on, ts::nrpe_server_path, "payload length", o.payload_length);
    if (enables(current_or(on, ts::nrpe_server_path, "allow arguments", "false"))) {
      o.arguments = enables(current_or(on, ts::nrpe_server_path, "allow nasty characters", "false")) ? "all" : "safe";
      notes.push_back("NRPE keeps accepting arguments, as the configuration has it. The checks added here are aliases and need none: "
                      "`allow arguments = false` under [" + std::string(ts::nrpe_server_path) + "] is the safer setting.");
    }
    if (tls == "legacy") {
      notes.push_back("NRPE is set up for legacy check_nrpe: the traffic is encrypted with anonymous ciphers and nobody is verified.");
    } else if (tls == "encrypted") {
      notes.push_back("NRPE traffic is encrypted, but a caller is only checked against the allowed hosts. tls=certificate verifies it.");
    }
    if (loopback_only(o.allowed_hosts)) {
      notes.push_back("Only this machine may call NRPE. Name the monitoring server with --set allowed-hosts=<address>.");
    }
    return ts::nrpe_server_settings(o);
  }
  if (to.id == "nsca") {
    ts::nsca_client o;
    o.address = a["address"];
    o.port = a["port"];
    o.password = a["password"];
    o.encryption = a["encryption"];
    o.hostname = a["hostname"];
    if (o.password.empty()) {
      notes.push_back("No NSCA password is set. NSCA derives its key from the password, so an empty one is a well-known key: "
                      "pass --set password=<the key in the daemon's nsca.cfg>.");
    }
    return ts::nsca_client_settings(o);
  }
  if (to.id == "nrdp") {
    ts::nrdp_client o;
    o.address = a["address"];
    o.token = a["token"];
    o.hostname = a["hostname"];
    return ts::nrdp_client_settings(o);
  }
  if (to.id == "checkmk") {
    ts::checkmk_server o;
    o.allowed_hosts = a["allowed-hosts"];
    o.port = a["port"];
    if (o.port.find_first_not_of("0123456789") != std::string::npos) throw setup_error("port must be a port number, got: " + o.port);
    if (loopback_only(o.allowed_hosts)) {
      notes.push_back("Only this machine may fetch the Checkmk agent. Name the Checkmk server with --set allowed-hosts=<address>.");
    }
    return ts::checkmk_server_settings(o);
  }
  if (to.id == "icinga2-agent") {
    ts::icinga_agent o;
    o.parent_host = a["parent-host"];
    o.parent_port = a["parent-port"];
    o.parent_endpoint = a["parent-endpoint"];
    o.endpoint_name = a["endpoint-name"];
    o.ticket = a["ticket"];
    return ts::icinga_agent_settings(o);
  }
  if (to.id == "icinga2-passive") {
    ts::icinga_client o;
    o.address = a["address"];
    o.username = a["username"];
    o.password = a["password"];
    o.hostname = a["hostname"];
    return ts::icinga_client_settings(o);
  }
  if (to.id == "op5") {
    ts::op5_client o;
    o.server = a["server"];
    o.user = a["user"];
    o.password = a["password"];
    o.interval = a["interval"];
    return ts::op5_client_settings(o);
  }
  if (to.id == "prometheus") {
    ts::prometheus_scrape o;
    o.user = a["user"];
    if (!valid_id(lower(o.user))) throw setup_error("user is a plain name (letters, digits, underscores), got: " + o.user);
    o.allowed_hosts = a["allowed-hosts"];
    const std::string user_path = std::string(ts::web_server_path) + "/users/" + o.user;
    std::string stored;
    if (!a["password"].empty()) {
      o.password_hash = on.hash_password ? on.hash_password(a["password"]) : a["password"];
      if (o.password_hash.empty()) throw setup_error("The password could not be hashed, so the scrape user was not planned");
      // Hashing salts, so the same password never compares equal to what is
      // stored: say so rather than show a change nobody asked for.
      if (current(on, user_path, "password", stored)) {
        notes.push_back("The password of the web user " + o.user + " is replaced. Leave --set password out to keep the one it has.");
      }
    } else if (current(on, user_path, "password", stored)) {
      o.password_hash = stored;
    } else {
      throw setup_error("The target prometheus needs more to go on:\n  --set password=<a password for the scrape user " + o.user + ">");
    }
    notes.push_back("The scrape user " + o.user + " holds the role `" + std::string(ts::web_metrics_role) +
                    "`: it may read the metrics and nothing else. A web server that was never set up (certificate, port, the admin password) "
                    "is set up with `nscp web install`.");
    return ts::prometheus_scrape_settings(o);
  }
  if (to.id == "graphite") {
    ts::graphite_client o;
    o.address = a["address"];
    o.hostname = a["hostname"];
    return ts::graphite_client_settings(o);
  }
  throw setup_error("The target " + to.id + " has no settings");
}

}  // namespace

// --- Targets --------------------------------------------------------------

const std::vector<target> &targets() {
  static const std::vector<target> all = {
      make_target("nrpe", "NRPE (Nagios, Naemon, Icinga 1)", {"CheckHelpers"},
                  {ask("allowed-hosts", "The monitoring server(s) allowed to call NRPE", "127.0.0.1", "/settings/default", "allowed hosts"),
                   ask("port", "The port NRPE listens on", "5666", ts::nrpe_server_path, "port"),
                   ask("tls", "certificate, encrypted or legacy", "encrypted"),
                   ask("ca", "The CA callers' certificates are issued from (tls=certificate)", "", ts::nrpe_server_path, "ca")},
                  delivery::alias, "", "An alias, called without arguments"),
      make_target("nsca", "NSCA, passive", {"Scheduler"},
                  {required(ask("address", "address of the NSCA server", "", ts::nsca_target_path, "address")),
                   ask("port", "The port the nsca daemon listens on (5667 unless it was changed)", "", ts::nsca_target_path, "port"),
                   secret(ask("password", "The key in the daemon's nsca.cfg", "", ts::nsca_target_path, "password")),
                   ask("encryption", "The cipher, the daemon's decryption_method", "aes256", ts::nsca_target_path, "encryption"),
                   hostname_question(ts::nsca_client_path)},
                  delivery::schedule, "NSCA", "A schedule entry submitting on the NSCA channel"),
      make_target("nrdp", "NRDP, passive", {"Scheduler"},
                  {required(ask("address", "url of the NRDP server, e.g. https://monitor.example.com/nrdp/", "", ts::nrdp_target_path, "address")),
                   required(secret(ask("token", "the NRDP token", "", ts::nrdp_target_path, "token"))), hostname_question(ts::nrdp_client_path)},
                  delivery::schedule, "NRDP", "A schedule entry submitting on the NRDP channel"),
      make_target("checkmk", "Checkmk", {},
                  {required(ask("allowed-hosts", "address of the Checkmk server", "", ts::checkmk_server_path, "allowed hosts")),
                   ask("port", "The port the agent listens on", "6556", ts::checkmk_server_path, "port")},
                  delivery::none, "", "Nothing per check: the agent's sections come with the module"),
      make_target("icinga2-agent", "Icinga 2, as an agent", {},
                  {required(ask("parent-host", "address of the Icinga 2 parent (master or satellite)", "", ts::icinga_agent_path, "parent host")),
                   required(ask("parent-endpoint", "the parent's endpoint name (its certificate's common name)", "", ts::icinga_agent_path,
                                "parent endpoint")),
                   ask("parent-port", "The port the parent listens on", "5665", ts::icinga_agent_path, "parent port"),
                   ask("endpoint-name", "This agent's endpoint name (the lower-cased host name unless set)", "", ts::icinga_agent_path, "endpoint name"),
                   secret(ask("ticket", "The ticket the parent issued for this endpoint, when it signs by ticket", "", ts::icinga_agent_path, "ticket"))},
                  delivery::icinga_command, "", "A command Icinga 2 calls through the agent"),
      make_target("icinga2-passive", "Icinga 2, passive", {"Scheduler"},
                  {required(ask("address", "address of the Icinga 2 REST API (host, host:port or url)", "", ts::icinga_target_path, "address")),
                   required(ask("username", "the API user", "", ts::icinga_target_path, "username")),
                   required(secret(ask("password", "the API user's password", "", ts::icinga_target_path, "password"))),
                   hostname_question(ts::icinga_client_path)},
                  delivery::schedule, "ICINGA", "A schedule entry submitting on the ICINGA channel; the module creates the host and its services"),
      make_target("op5", "Op5 Monitor", {"Op5Client"},
                  {required(ask("server", "url of the Op5 server, e.g. https://monitor.example.com", "", ts::op5_path, "server")),
                   required(ask("user", "the user to log in as", "", ts::op5_path, "user")),
                   required(secret(ask("password", "that user's password", "", ts::op5_path, "password"))),
                   ask("interval", "How often results are sent", "5m", ts::op5_path, "interval")},
                  delivery::op5_check, "", "A check registered with the server"),
      make_target("prometheus", "Prometheus", {},
                  {ask("user", "The web user Prometheus scrapes as", "prometheus"),
                   secret(ask("password", "A password for the scrape user")),
                   ask("allowed-hosts", "The Prometheus server(s) allowed to reach the web server", "", ts::web_server_path, "allowed hosts")},
                  delivery::none, "", "Nothing per check: the metrics are scraped"),
      make_target("graphite", "Graphite", {"Scheduler"},
                  {required(ask("address", "address of the Graphite server (host or host:port)", "", ts::graphite_target_path, "address")),
                   hostname_question(ts::graphite_client_path)},
                  delivery::schedule, "GRAPHITE", "A schedule entry submitting its performance data on the GRAPHITE channel"),
  };
  return all;
}

const target &find_target(const std::string &id) {
  const std::string wanted = lower(trim(id));
  std::string ids;
  for (const target &t : targets()) {
    if (t.id == wanted) return t;
    ids += (ids.empty() ? "" : ", ") + t.id;
  }
  // Icinga 2 is two targets, and which one is the user's to say.
  if (wanted == "icinga2" || wanted == "icinga") {
    throw setup_error("Icinga 2 is two targets: icinga2-agent (Icinga schedules the checks and this agent runs them) or icinga2-passive "
                      "(this host submits its results through the Icinga 2 REST API)");
  }
  throw setup_error("No target called " + id + ". The targets are: " + ids);
}

// --- Check proposals --------------------------------------------------------

const std::vector<std::string> &fact_modules() {
  static const std::vector<std::string> all = {"CheckDisk", "CheckTaskSched"};
  return all;
}

std::vector<std::map<std::string, std::string>> read_records(const discovery_api::agent &agent, const std::string &probe, std::vector<std::string> &notes) {
  std::vector<std::map<std::string, std::string>> out;
  std::string envelope;
  // Busy is somebody else asking the same thing: wait, as suggest() does.
  for (int attempt = 0; attempt < 50; ++attempt) {
    envelope = agent.run ? agent.run(probe, "") : std::string();
    PB::Discovery::DiscoveryResponseMessage message;
    if (!message.ParseFromString(envelope) || message.payload_size() == 0 || !message.payload(0).busy()) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    notes.push_back(probe + ": discovery is not available in this agent");
    return out;
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  // No module answers it: not this platform, or the module is not loaded.
  if (!payload.found()) return out;
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    std::string reason = payload.result().message();
    while (!reason.empty() && (reason.back() == '\n' || reason.back() == '\r' || reason.back() == ' ')) reason.pop_back();
    notes.push_back(probe + ": " + (reason.empty() ? "the probe failed" : reason));
    return out;
  }
  for (const PB::Facts::Value &record : payload.records().values()) {
    if (!record.has_object_value()) continue;
    std::map<std::string, std::string> fields;
    for (const PB::Facts::Field &f : record.object_value().fields()) {
      // kind_case, not has_: older protobuf does not generate has_ for a
      // scalar inside a oneof.
      switch (f.value().kind_case()) {
        case PB::Facts::Value::kStringValue:
          fields[f.key()] = f.value().string_value();
          break;
        case PB::Facts::Value::kIntValue:
          fields[f.key()] = std::to_string(f.value().int_value());
          break;
        case PB::Facts::Value::kUintValue:
          fields[f.key()] = std::to_string(f.value().uint_value());
          break;
        case PB::Facts::Value::kBoolValue:
          fields[f.key()] = f.value().bool_value() ? "true" : "false";
          break;
        default:
          break;
      }
    }
    if (!fields["id"].empty()) out.push_back(fields);
  }
  return out;
}

proposals gather_proposals(const discovery_api::agent &agent, const discovery_api::suggestions &suggested) {
  proposals out;
  discovery_checks::host host;
  // The two the module suggestions were made from were asked a moment ago:
  // what went wrong with them is in `suggested`, and not said twice.
  std::vector<std::string> said;
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.services", said)) {
    discovery_checks::service s;
    s.name = r.at("id");
    for (const std::pair<const std::string, std::string> &f : r) {
      if (f.first == "display_name") s.display_name = f.second;
      if (f.first == "start_type") s.start_type = f.second;
      if (f.first == "state") s.state = f.second;
    }
    host.services.push_back(s);
  }
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.software", said)) host.software.insert(r.at("id"));
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.volumes", out.notes)) {
    discovery_checks::volume v;
    v.id = r.at("id");
    for (const std::pair<const std::string, std::string> &f : r) {
      if (f.first == "filesystem") v.filesystem = f.second;
      if (f.first == "type") v.type = f.second;
      if (f.first == "size_bytes") {
        try {
          v.size_bytes = std::stoull(f.second);
        } catch (const std::exception &) {
          v.size_bytes = 0;
        }
      }
    }
    host.volumes.push_back(v);
  }
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.tasks", out.notes)) {
    discovery_checks::task t;
    t.id = r.at("id");
    for (const std::pair<const std::string, std::string> &f : r) {
      if (f.first == "name") t.name = f.second;
      if (f.first == "enabled") t.enabled = f.second == "true";
      if (f.first == "hidden") t.hidden = f.second == "true";
    }
    host.tasks.push_back(t);
  }
  const discovery_api::modules known = discovery_api::list_modules(agent);
  out.found = discovery_checks::recommend(host, [&](const std::string &m) { return known.available.count(m) > 0; });
  return out;
}

std::vector<proposal> select(const proposals &all, const std::string &selector) {
  const std::string how = lower(trim(selector));
  std::vector<proposal> out;
  if (how == "none") return out;
  if (how == "all") return all.found;
  if (how.empty() || how == tier_recommended || how == "found") {
    for (const proposal &p : all.found) {
      if (!p.baseline && (how == "found" || p.tier == tier_recommended)) out.push_back(p);
    }
    return out;
  }
  for (const std::string &id : split(how)) {
    bool found = false;
    for (const proposal &p : all.found) {
      if (p.id != id) continue;
      found = true;
      bool taken = false;
      for (const proposal &o : out) taken = taken || o.id == id;
      if (!taken) out.push_back(p);
    }
    if (!found) throw setup_error("No proposed check is called " + id + " (see: nscp discovery --suggest-checks)");
  }
  return out;
}

namespace {
json::object proposal_to_json(const proposal &p) {
  json::object node;
  node["id"] = p.id;
  node["module"] = p.module;
  node["command"] = p.command;
  node["arguments"] = p.arguments;
  node["why"] = p.why;
  node["tier"] = p.tier;
  node["interval"] = p.interval;
  node["baseline"] = p.baseline;
  return node;
}
json::array notes_to_json(const std::vector<std::string> &notes) {
  json::array out;
  for (const std::string &n : notes) out.push_back(json::string(n));
  return out;
}
}  // namespace

std::string to_json(const proposals &all) {
  json::object out;
  json::array checks;
  for (const proposal &p : all.found) checks.push_back(proposal_to_json(p));
  out["checks"] = checks;
  out["notes"] = notes_to_json(all.notes);
  return json::serialize(out);
}

std::string to_text(const proposals &all) {
  std::string out;
  for (const bool baseline : {false, true}) {
    std::string body;
    for (const proposal &p : all.found) {
      if (p.baseline != baseline) continue;
      body += "\n  " + p.id + (baseline ? "" : " (" + p.tier + ")") + ": " + p.command_line();
      if (!p.why.empty()) body += "\n    " + p.why;
    }
    if (baseline && body.empty()) continue;
    out += std::string(out.empty() ? "" : "\n") + (baseline ? "For every host (not preselected):" : "Found on this host:") +
           (body.empty() ? "\n  Nothing on this host that a check is proposed for." : body);
  }
  if (!all.notes.empty()) {
    out += "\nSome of the host could not be looked at, so a check may be missing:";
    for (const std::string &n : all.notes) out += "\n  " + n;
  }
  return out;
}

// --- The plan ---------------------------------------------------------------

plan make_plan(const target &to, const selection &chosen, const host &on) {
  plan out;
  out.target = to.id;
  out.target_name = to.name;

  resolved answers = resolve(to, chosen.answers, on);
  ts::settings wanted = settings_for(to, answers, on, out.notes);
  for (const std::string &module : to.modules) ts::detail::put(wanted, ts::modules_path, module, "enabled");

  // The check modules. One the configuration says something else about is
  // someone's decision (`CheckDisk = disabled`): said, and left alone.
  std::set<std::string> left_alone;
  for (const std::string &module : chosen.modules) {
    std::string now;
    if (current(on, ts::modules_path, module, now) && !enables(now)) {
      left_alone.insert(module);
      out.notes.push_back(module + " is left alone: the configuration says \"" + module + " = " + now + "\".");
      continue;
    }
    ts::detail::put(wanted, ts::modules_path, module, "enabled");
  }

  for (const proposal &p : chosen.checks) {
    if (!valid_id(p.id)) throw setup_error("A check needs a plain name (lower case letters, digits, underscores), got: " + p.id);
    if (left_alone.count(p.module) > 0) {
      out.notes.push_back("The check " + p.id + " is not added: it needs " + p.module + ".");
      continue;
    }
    switch (to.how) {
      case delivery::alias:
        ts::detail::put(wanted, alias_path, p.id, p.command_line());
        break;
      case delivery::schedule: {
        const std::string path = std::string(schedules_path) + "/" + p.id;
        ts::detail::put(wanted, path, "command", p.command_line());
        ts::detail::put(wanted, path, "interval", p.interval.empty() ? default_interval : p.interval);
        ts::detail::put(wanted, path, "channel", to.channel);
        break;
      }
      case delivery::icinga_command:
        ts::detail::put(wanted, ts::icinga_agent_commands_path, p.id, p.command_line());
        break;
      case delivery::op5_check:
        ts::detail::put(wanted, ts::op5_checks_path, p.id, p.command_line());
        break;
      case delivery::none:
        continue;
    }
    out.checks.push_back(p);
  }
  if (to.how == delivery::none && !chosen.checks.empty()) {
    out.notes.push_back(to.name + " takes no checks one by one (" + lower(to.becomes.substr(0, 1)) + to.becomes.substr(1) + "), so none are added.");
  }

  // Only what differs, and a key once: the last word on it wins.
  for (std::size_t i = 0; i < wanted.size(); ++i) {
    const setting &s = wanted[i];
    bool later = false;
    for (std::size_t j = i + 1; j < wanted.size(); ++j) later = later || (wanted[j].path == s.path && wanted[j].key == s.key);
    if (later) continue;
    change c;
    c.path = s.path;
    c.key = s.key;
    c.value = s.value;
    c.secret = s.secret;
    std::string now;
    const bool has = on.current && on.current(s.path, s.key, now);
    if (has && (now == s.value || (s.path == ts::modules_path && enables(now) && enables(s.value)))) continue;
    // Clearing a key that is not there changes nothing.
    if (!has && s.value.empty()) continue;
    c.replaces = has && !now.empty();
    c.previous = now;
    out.changes.push_back(c);
  }
  return out;
}

std::string to_json(const plan &p) {
  json::object out;
  json::object to;
  to["id"] = p.target;
  to["name"] = p.target_name;
  out["target"] = to;
  json::array checks;
  for (const proposal &c : p.checks) checks.push_back(proposal_to_json(c));
  out["checks"] = checks;
  json::array changes;
  for (const change &c : p.changes) {
    json::object node;
    node["path"] = c.path;
    node["key"] = c.key;
    node["value"] = c.secret ? std::string("***") : c.value;
    if (c.replaces) node["previous"] = c.secret ? std::string("***") : c.previous;
    node["secret"] = c.secret;
    changes.push_back(node);
  }
  out["changes"] = changes;
  out["notes"] = notes_to_json(p.notes);
  return json::serialize(out);
}

std::string to_text(const plan &p) {
  std::string out = "Target: " + p.target_name;
  if (!p.checks.empty()) {
    out += "\nChecks:";
    for (const proposal &c : p.checks) {
      out += "\n  " + c.id + ": " + c.command_line();
      if (!c.why.empty()) out += "\n    " + c.why;
    }
  }
  if (p.changes.empty()) {
    out += "\nNo changes: the configuration already says all of this.";
  } else {
    out += "\nChanges:";
    std::vector<std::string> paths;
    for (const change &c : p.changes) {
      if (std::find(paths.begin(), paths.end(), c.path) == paths.end()) paths.push_back(c.path);
    }
    for (const std::string &path : paths) {
      out += "\n  [" + path + "]";
      for (const change &c : p.changes) {
        if (c.path != path) continue;
        out += std::string("\n  ") + (c.replaces ? "~ " : "+ ") + c.key + " = " + (c.secret ? "***" : c.value);
        if (c.replaces) out += " (was: " + (c.secret ? std::string("***") : c.previous) + ")";
      }
    }
  }
  if (!p.notes.empty()) {
    out += "\nNotes:";
    for (const std::string &n : p.notes) out += "\n  " + n;
  }
  return out;
}

// --- Server-side definitions ------------------------------------------------

namespace {
// 5m -> 300; a bare number is seconds, as the scheduler reads it. 0 when it
// is not an interval.
unsigned long long seconds(const std::string &interval) {
  const std::string s = trim(interval);
  std::size_t digits = 0;
  while (digits < s.size() && std::isdigit(static_cast<unsigned char>(s[digits]))) ++digits;
  if (digits == 0 || digits > 9) return 0;
  const unsigned long long n = std::stoull(s.substr(0, digits));
  const std::string unit = lower(trim(s.substr(digits)));
  if (unit.empty() || unit == "s") return n;
  if (unit == "m") return n * 60;
  if (unit == "h") return n * 3600;
  if (unit == "d") return n * 86400;
  if (unit == "w") return n * 604800;
  return 0;
}
}  // namespace

delivered read_delivered(const target &to, const reader &from, const std::string &hostname) {
  delivered out;
  out.hostname = hostname;
  const auto keys_of = [&](const std::string &path) {
    for (const std::string &key : from.keys(path)) out.checks.push_back(std::make_pair(key, std::string()));
  };
  switch (to.how) {
    case delivery::alias:
      keys_of(alias_path);
      break;
    case delivery::icinga_command:
      keys_of(ts::icinga_agent_commands_path);
      out.details["endpoint"] = from.get(ts::icinga_agent_path, "endpoint name", lower(hostname));
      break;
    case delivery::op5_check:
      keys_of(ts::op5_checks_path);
      break;
    case delivery::schedule: {
      const std::string defaults = std::string(schedules_path) + "/default";
      const std::string channel = from.get(defaults, "channel", "NSCA");
      const std::string interval = from.get(defaults, "interval", "");
      for (const std::string &name : from.sections(schedules_path)) {
        if (name == "default") continue;
        const std::string path = std::string(schedules_path) + "/" + name;
        if (lower(from.get(path, "channel", channel)) != lower(to.channel)) continue;
        out.checks.push_back(std::make_pair(name, from.get(path, "interval", interval)));
      }
      break;
    }
    case delivery::none:
      break;
  }
  if (to.id == "prometheus") {
    out.details["port"] = from.get(ts::web_server_path, "port", "8443");
    const std::string users = std::string(ts::web_server_path) + "/users";
    for (const std::string &user : from.sections(users)) {
      if (from.get(users + "/" + user, "role", "") == ts::web_metrics_role && out.details.count("user") == 0) out.details["user"] = user;
    }
  }
  return out;
}

std::string export_definitions(const target &to, const delivered &what) {
  std::string out;
  const std::string none = "# Nothing to define on the server for " + to.name + ": ";
  if (to.id == "prometheus") {
    const std::map<std::string, std::string>::const_iterator user = what.details.find("user");
    const std::map<std::string, std::string>::const_iterator port = what.details.find("port");
    out = "# A scrape job for prometheus.yml. The password is the one the scrape user was given.\n"
          "scrape_configs:\n"
          "  - job_name: nsclient\n"
          "    scheme: https\n"
          "    metrics_path: /api/v2/openmetrics\n"
          "    basic_auth:\n"
          "      username: " +
          (user == what.details.end() ? std::string("prometheus") : user->second) +
          "\n"
          "      password: <password>\n"
          "    static_configs:\n"
          "      - targets: [\"" +
          what.hostname + ":" + (port == what.details.end() ? std::string("8443") : port->second) + "\"]\n";
    return out;
  }
  if (to.id == "icinga2-passive") return none + "the module creates the host and its services itself.\n";
  if (to.how == delivery::none) return none + lower(to.becomes.substr(0, 1)) + to.becomes.substr(1) + ".\n";
  if (to.how == delivery::op5_check) return none + "Op5Client registers the host and its checks with the server.\n";
  if (to.id == "graphite") return none + "Graphite stores what it is sent.\n";
  if (what.checks.empty()) return "# No checks are set up for " + to.name + " yet (see: nscp setup --target " + to.id + ").\n";

  if (to.how == delivery::alias) {
    out = "# Nagios service definitions for " + what.hostname + ": one per alias, called through check_nrpe.\n";
    for (const std::pair<std::string, std::string> &c : what.checks) {
      out += "define service {\n"
             "    use                     generic-service\n"
             "    host_name               " +
             what.hostname +
             "\n"
             "    service_description     " +
             c.first +
             "\n"
             "    check_command           check_nrpe!" +
             c.first + "\n}\n";
    }
    return out;
  }
  if (to.how == delivery::schedule) {
    out = "# Passive service definitions for " + what.hostname + ": a result is stale after twice its interval.\n";
    for (const std::pair<std::string, std::string> &c : what.checks) {
      const unsigned long long every = seconds(c.second);
      out += "define service {\n"
             "    use                     generic-service\n"
             "    host_name               " +
             what.hostname +
             "\n"
             "    service_description     " +
             c.first +
             "\n"
             "    active_checks_enabled   0\n"
             "    passive_checks_enabled  1\n";
      if (every > 0) {
        out += "    check_freshness         1\n"
               "    freshness_threshold     " +
               std::to_string(every * 2) + "\n";
      }
      out += "    check_command           check_dummy!3!\"No result received\"\n}\n";
    }
    return out;
  }
  // icinga2-agent
  const std::map<std::string, std::string>::const_iterator endpoint = what.details.find("endpoint");
  const std::string agent = endpoint == what.details.end() ? what.hostname : endpoint->second;
  out = "// Icinga 2 objects for " + what.hostname + ": each command is run on the agent endpoint " + agent + ".\n";
  for (const std::pair<std::string, std::string> &c : what.checks) {
    out += "object CheckCommand \"" + c.first + "\" {\n  command = [ \"" + c.first + "\" ]\n}\n";
    out += "object Service \"" + c.first + "\" {\n  import \"generic-service\"\n  host_name = \"" + what.hostname + "\"\n  check_command = \"" + c.first +
           "\"\n  command_endpoint = \"" + agent + "\"\n}\n";
  }
  return out;
}

}  // namespace discovery_setup
