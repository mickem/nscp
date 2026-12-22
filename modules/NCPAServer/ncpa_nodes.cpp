// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_nodes.hpp"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <cctype>
#include <cmath>
#include <memory>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <str/xtos.hpp>
#include <utility>

namespace ncpa {

const char *const kImproperRange = "Improper warning/critical format.";

namespace sh = modern_filter::shorthand;

namespace {

// Separates the rows of the lists the queries are asked for. Neither a core
// name, a number nor a user name contains it.
const char *const kRowSeparator = ",";

// A number as a check rendered it. Every value the queries ask for is a whole,
// non-negative number (percentages, bytes under decimals=0, seconds), so the
// digits are read without the locale - a Swedish std::stod stops at a '.'.
// `unit` is a suffix the check appends (check_memory's "B" under byte-unit=B,
// check_uptime's "s" under max-unit=s).
bool parse_number(std::string text, double &out, const char unit = '\0') {
  boost::algorithm::trim(text);
  if (unit != '\0' && !text.empty() && text.back() == unit) text.pop_back();
  unsigned long long whole = 0;
  if (!str::parse_unsigned(text, whole)) return false;
  out = static_cast<double>(whole);
  return true;
}

std::vector<std::string> split(const std::string &text, const char *separator) {
  std::vector<std::string> out;
  boost::algorithm::split(out, text, boost::algorithm::is_any_of(separator));
  return out;
}

// A whole number a check renders as text, as the integer NCPA reports - byte
// counts are ints there, and "%d" vs "%0.2f" reaches the Nagios line.
value as_int(const double v) { return value::from_int(static_cast<long long>(std::llround(v))); }

std::shared_ptr<leaf_node> leaf(const std::string &name, values_type vals, const std::string &unit, const bool scalar = true) {
  auto out = std::make_shared<leaf_node>(name, std::move(vals), unit);
  out->set_scalar(scalar);
  return out;
}

// memory/virtual or memory/swap from its three numbers, in bytes. The
// percentage is computed rather than read: NCPA's `percent` is the used share
// rounded to one decimal, as psutil rounds it.
node_ptr memory_node(const std::string &name, const double total, const double free, const double used) {
  const double percent = total > 0 ? std::round((1000.0 * used) / total) / 10.0 : 0;
  const auto out = std::make_shared<runnable_parent_node>(name, "percent", "%");
  // Child order is the order the secondary values appear in the check line, so
  // it is part of the output contract, not an implementation detail.
  if (name == "virtual") {
    out->set_custom_output("Memory usage was");
    // NCPA sets this on memory/virtual only; see
    // https://github.com/NagiosEnterprises/ncpa/issues/783.
    out->set_add_primary_to_perfdata(true);
    out->add(leaf("available", values_type{as_int(free)}, "B"));
    out->add(leaf("total", values_type{as_int(total)}, "B"));
    out->add(leaf("percent", values_type{value::from_double(percent)}, "%"));
    out->add(leaf("free", values_type{as_int(free)}, "B"));
    out->add(leaf("used", values_type{as_int(used)}, "B"));
  } else {
    out->set_custom_output("Swap usage was");
    out->set_include({"total", "used", "free", "percent"});
    out->add(leaf("used", values_type{as_int(used)}, "B"));
    out->add(leaf("total", values_type{as_int(total)}, "B"));
    out->add(leaf("percent", values_type{value::from_double(percent)}, "%"));
    out->add(leaf("free", values_type{as_int(free)}, "B"));
  }
  return out;
}

// What a check request on a node is judged by: the query and its keyword.
struct target {
  std::string source;
  sh::spec spec;
  // A byte value, whose thresholds are in the `units` the request scales to.
  bool bytes;
};

bool find_target(const std::vector<std::string> &path, target &out) {
  const auto set = [&out](const std::string &source, const sh::spec &s, const bool bytes) {
    out.source = source;
    out.spec = s;
    out.bytes = bytes;
    return true;
  };
  if (path.size() == 2 && path[0] == "cpu") {
    // check_cpu's own keywords: load is user + system, as NCPA's percent.
    static const char *const keywords[][2] = {{"percent", "load"}, {"user", "user"}, {"system", "system"}, {"idle", "idle"}};
    for (const auto &k : keywords) {
      if (path[1] == k[0]) return set("cpu", sh::spec(k[1], sh::above, sh::unit_percent_number), false);
    }
    // The generic count of the rows the filter kept: one per core.
    if (path[1] == "count") return set("cpu", sh::spec("count", sh::above), false);
    return false;
  }
  if ((path.size() == 2 || path.size() == 3) && path[0] == "memory" && (path[1] == "virtual" || path[1] == "swap")) {
    // check_memory and check_pagefile share the keywords. The parent's check is
    // on its primary child, the used share.
    if (path.size() == 2 || path[2] == "percent") return set(path[1], sh::spec("used", sh::above, sh::unit_percent), false);
    if (path[2] == "used") return set(path[1], sh::spec("used", sh::above), true);
    if (path[2] == "total") return set(path[1], sh::spec("size", sh::above), true);
    if (path[2] == "free" || (path[2] == "available" && path[1] == "virtual")) return set(path[1], sh::spec("free", sh::above), true);
    return false;
  }
  if (path.size() == 2 && path[0] == "system" && path[1] == "uptime") return set("uptime", sh::spec("uptime", sh::above, sh::unit_seconds), false);
  if (path.size() == 2 && path[0] == "user" && path[1] == "count") return set("user", sh::spec("count", sh::above), false);
  return false;
}

// Multiply the bounds of a range, keeping its shape.
bool scale_range(const std::string &text, const double factor, std::string &out) {
  sh::detail::range r;
  if (!sh::detail::parse_range(text, r)) return false;
  const auto scale = [factor](const std::string &bound, std::string &scaled) {
    double v = 0;
    if (!parse_number(bound, v)) return false;
    scaled = sh::detail::render_number(v * factor);
    return true;
  };
  std::string start = r.start, end = r.end;
  if (!start.empty() && start != "~" && !scale(r.start, start)) return false;
  if (!end.empty() && !scale(r.end, end)) return false;
  out = (r.inside ? "@" : "") + (r.has_colon ? start + ":" : std::string()) + end;
  return true;
}

// NCPA's `units` factor for a byte value; 1 for none (and for B, which only
// truncates).
double byte_factor(const std::string &units) {
  static const struct {
    const char *name;
    double factor;
  } factors[] = {{"K", 1e3}, {"M", 1e6}, {"G", 1e9}, {"T", 1e12}, {"KI", 1024.0}, {"MI", 1048576.0}, {"GI", 1073741824.0}, {"TI", 1099511627776.0}};
  const std::string u = boost::algorithm::to_upper_copy(units);
  for (const auto &f : factors) {
    if (u == f.name) return f.factor;
  }
  return 1.0;
}

std::string capitalized_family(const std::string &family) {
  // NCPA reports platform.system(): Linux, Windows, Darwin.
  if (family.empty()) return family;
  std::string out = boost::algorithm::to_lower_copy(family);
  out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
  return out;
}

void read_string(const PB::Facts::Object &object, const std::string &key, std::string &out) {
  for (const PB::Facts::Field &field : object.fields()) {
    if (field.key() == key && field.value().kind_case() == PB::Facts::Value::kStringValue) out = field.value().string_value();
  }
}

}  // namespace

os_facts parse_os_facts(const std::string &envelope) {
  os_facts out;
  PB::Facts::FactsResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) return out;
  const PB::Facts::FactsResponseMessage::Response &payload = message.payload(0);
  if (!payload.has_facts() || payload.facts().kind_case() != PB::Facts::Value::kObjectValue) return out;
  const PB::Facts::Object &os = payload.facts().object_value();
  read_string(os, "family", out.family);
  read_string(os, "version", out.version);
  read_string(os, "arch", out.arch);
  return out;
}

bool range_expression(const std::string &range, const sh::spec &s, const double factor, std::string &out) {
  if (range.empty()) {
    out = "none";
    return true;
  }
  std::string text = boost::algorithm::trim_copy(range);
  if (text.size() > 1 && text[0] == ':') text.erase(0, 1);
  if (factor != 1.0 && !scale_range(text, factor, text)) return false;
  std::string error;
  return sh::detail::expand_range(s, text, out, error);
}

bool bind_check(const std::vector<std::string> &path, const request_options &opts, bound_check &out, std::string &error) {
  out = bound_check();
  if (opts.warning.empty() && opts.critical.empty()) return true;
  target t{std::string(), sh::spec(std::string(), sh::above), false};
  if (!find_target(path, t)) {
    // system/time is the one number no check measures. Everything else
    // without a target is a text node (the renderer answers NCPA's "could not
    // convert string to float"), a node without a check of its own, or one
    // that does not exist - each answered by the tree as NCPA answers it.
    if (path.size() == 2 && path[0] == "system" && path[1] == "time") {
      error = "UNKNOWN: Thresholds on system/time are not supported: no check measures it.";
      return false;
    }
    return true;
  }
  const std::string aggregate = boost::algorithm::to_lower_copy(opts.aggregate);
  // NCPA judges the value after it changed it; the check judges what it
  // measured. Only avg has a row of its own (check_cpu's `total`); a byte or
  // count node holds one value, which every aggregate leaves alone.
  const bool aggregated = (aggregate == "max" || aggregate == "min" || aggregate == "sum") && path[0] == "cpu" && path[1] != "count";
  if (opts.delta || aggregated) {
    error = "UNKNOWN: Thresholds on " + (opts.delta ? std::string("delta") : "aggregate=" + aggregate) + " values are not supported (" +
            boost::algorithm::join(path, "/") + "). Leave out -w/-c, or the " + (opts.delta ? "delta" : "aggregate") + " option.";
    return false;
  }
  const double factor = t.bytes && opts.unit.empty() ? byte_factor(opts.units) : 1.0;
  if (!range_expression(opts.warning, t.spec, factor, out.warning) || !range_expression(opts.critical, t.spec, factor, out.critical)) {
    error = kImproperRange;
    return false;
  }
  out.source = t.source;
  if (out.source == "cpu" && aggregate == "avg" && path[1] != "count") out.source = "cpu_total";
  return true;
}

query source_query(const std::string &source, const bound_check *check) {
  const bool bound = check != nullptr && check->source == source;
  query q;
  const auto thresholds = [&]() {
    q.arguments.push_back("warning=" + (bound ? check->warning : std::string("none")));
    q.arguments.push_back("critical=" + (bound ? check->critical : std::string("none")));
  };
  const auto list_syntax = [&](const std::string &top, const std::string &detail) {
    q.arguments.push_back("top-syntax=" + top);
    q.arguments.push_back("detail-syntax=" + detail);
    q.arguments.push_back(std::string("list-separator=") + kRowSeparator);
  };
  if (source == "cpu" || source == "cpu_total") {
    q.command = "check_cpu";
    // NCPA samples the CPU over a short interval; 5s is the shortest window
    // the collector keeps.
    q.arguments.push_back("time=5s");
    q.arguments.push_back(source == "cpu" ? "filter=core != 'total'" : "filter=core = 'total'");
    thresholds();
    list_syntax("%(list)", "%(core_id)=%(load)/%(user)/%(system)/%(idle)");
  } else if (source == "virtual" || source == "swap") {
    // NCPA's `virtual` is psutil's virtual_memory() - physical RAM - and its
    // `swap` the page file, which check_pagefile sums into a `total` row on
    // every platform.
    q.command = source == "virtual" ? "check_memory" : "check_pagefile";
    q.arguments.push_back(source == "virtual" ? "type=physical" : "filter=name = 'total'");
    thresholds();
    list_syntax("%(list)", "%(size)|%(used)|%(free)");
    // Whole bytes, so the renderer can scale them as NCPA would (`units`).
    q.arguments.push_back("byte-unit=B");
    q.arguments.push_back("decimals=0");
  } else if (source == "uptime") {
    q.command = "check_uptime";
    thresholds();
    list_syntax("%(list)", "%(uptime)");
    // Seconds, not "1w 2d 16:13".
    q.arguments.push_back("max-unit=s");
  } else if (source == "user") {
    q.command = "check_users";
    thresholds();
    // The count leads, so that no users ("0:") is told apart from a check that
    // answered something else; `ignored` keeps a threshold on the count
    // working when nobody is logged on.
    list_syntax("%(count):%(list)", "%(user)");
    q.arguments.push_back("empty-syntax=0:");
    q.arguments.push_back("empty-state=ignored");
  }
  return q;
}

bool core_index(const std::string &name, long &index) {
  std::string label = nscapi::metrics::core_label(name);
  if (label.empty() || !std::all_of(label.begin(), label.end(), [](const unsigned char c) { return std::isdigit(c) != 0; })) return false;
  try {
    index = std::stol(label);
  } catch (const std::exception &) {
    return false;
  }
  return true;
}

bool parse_cpu(const std::string &message, node_ptr &out) {
  // "core_0=12/8/4/88,core_1=..." per core, "total=7/5/2/93" for the total
  // row: load/user/system/idle.
  struct row {
    long index;
    double load, user, system, idle;
  };
  std::vector<row> rows;
  for (const std::string &text : split(message, kRowSeparator)) {
    const std::string::size_type eq = text.find('=');
    if (eq == std::string::npos) return false;
    const std::string name = boost::algorithm::trim_copy(text.substr(0, eq));
    const std::vector<std::string> v = split(text.substr(eq + 1), "/");
    row r{-1, 0, 0, 0, 0};
    if (v.size() != 4 || !parse_number(v[0], r.load) || !parse_number(v[1], r.user) || !parse_number(v[2], r.system) || !parse_number(v[3], r.idle))
      return false;
    if (name != "total" && !core_index(name, r.index)) return false;
    rows.push_back(r);
  }
  // check_cpu lists the cores by name (core_10 before core_2); NCPA by
  // number, and the perfdata labels percent_0.. follow that order.
  std::sort(rows.begin(), rows.end(), [](const row &a, const row &b) { return a.index < b.index; });
  values_type load, user, system, idle;
  for (const row &r : rows) {
    load.push_back(value::from_double(r.load));
    user.push_back(value::from_double(r.user));
    system.push_back(value::from_double(r.system));
    idle.push_back(value::from_double(r.idle));
  }
  const auto cpu = std::make_shared<parent_node>("cpu");
  cpu->add(leaf("count", values_type{value::from_int(static_cast<long long>(rows.size()))}, "cores", false));
  // NCPA reports cpu/{user,system,idle} as cumulative milliseconds of CPU time
  // (psutil.cpu_times()); check_cpu measures the same quantities as a share of
  // its window, and that is what these report - with a "%" unit that says so.
  cpu->add(leaf("idle", std::move(idle), "%", false));
  cpu->add(leaf("percent", std::move(load), "%", false));
  cpu->add(leaf("system", std::move(system), "%", false));
  cpu->add(leaf("user", std::move(user), "%", false));
  out = cpu;
  return true;
}

bool parse_memory(const std::string &name, const std::string &message, node_ptr &out) {
  // "<size>B|<used>B|<free>B"
  const std::vector<std::string> parts = split(message, "|");
  double total = 0, used = 0, free = 0;
  if (parts.size() != 3 || !parse_number(parts[0], total, 'B') || !parse_number(parts[1], used, 'B') || !parse_number(parts[2], free, 'B')) return false;
  out = memory_node(name, total, free, used);
  return true;
}

bool parse_uptime(const std::string &message, double &seconds) { return parse_number(message, seconds, 's'); }

bool parse_users(const std::string &message, std::vector<std::string> &users) {
  // "<count>:<user>,<user>"
  const std::string::size_type colon = message.find(':');
  double count = 0;
  if (colon == std::string::npos || !parse_number(message.substr(0, colon), count)) return false;
  users.clear();
  const std::string list = message.substr(colon + 1);
  if (!list.empty()) users = split(list, kRowSeparator);
  return users.size() == static_cast<std::size_t>(count);
}

node_ptr build_system(const os_facts &os, const std::string &host_name, const tree_options &options, const double now, const double *uptime) {
  const auto system = std::make_shared<parent_node>("system");
  // NCPA's order. A value no source holds is left out rather than invented:
  // the kernel build string (`version` off Windows) and the time zone have
  // none, and the `os` facts are opt-in.
  const auto text = [&system](const std::string &name, const std::string &v) {
    if (!v.empty()) system->add(leaf(name, values_type{value::from_string(v)}, ""));
  };
  const bool windows = os.family == "windows";
  text("node", host_name);
  text("machine", os.arch);
  if (uptime != nullptr) system->add(leaf("uptime", values_type{value::from_double(std::floor(*uptime))}, "s"));
  // platform.version() is the build number on Windows ("10.0.20348") and the
  // kernel build string elsewhere; platform.release() the other way round.
  text("version", windows ? os.version : std::string());
  system->add(leaf("time", values_type{value::from_double(now)}, ""));
  text("release", windows ? std::string() : os.version);
  // The node exists either way: the XI wizard reads it, so removing it would
  // break discovery rather than hide anything.
  text("agent_version", options.expose_version ? options.agent_version : std::string("hidden"));
  text("system", capitalized_family(os.family));
  // What Python's platform.processor() answers on Linux: the architecture.
  text("processor", os.arch);
  return system;
}

node_ptr build_user(const std::vector<std::string> &users) {
  const auto user = std::make_shared<parent_node>("user");
  user->add(leaf("count", values_type{value::from_int(static_cast<long long>(users.size()))}, "users"));
  values_type names;
  names.reserve(users.size());
  for (const std::string &name : users) names.push_back(value::from_string(name));
  user->add(leaf("list", std::move(names), "users", false));
  return user;
}

node_ptr build_section(const std::string &name, const tree_sources &src, const bound_check *check, int &status, std::string &error) {
  status = 0;
  error.clear();
  // Run one source's query. False when it did not answer with its list, in
  // which case its part of the node is left out and, when the request's check
  // is bound to it, the check's own message is the answer.
  const auto run = [&](const std::string &source, std::string &message) {
    const int code = src.run(source_query(source, check), message);
    if (check != nullptr && check->source == source) status = code;
    return code;
  };
  const auto failed = [&](const std::string &source, const std::string &message) {
    if (error.empty()) error = message.empty() ? "no answer from " + source_query(source, nullptr).command : message;
    if (check != nullptr && check->source == source) status = 3;
  };

  if (name == "cpu") {
    const std::string source = check != nullptr && check->source == "cpu_total" ? "cpu_total" : "cpu";
    std::string message;
    run(source, message);
    node_ptr cpu;
    if (parse_cpu(message, cpu)) return cpu;
    failed(source, message);
    return std::make_shared<parent_node>("cpu");
  }
  if (name == "memory") {
    const auto memory = std::make_shared<parent_node>("memory");
    for (const char *source : {"virtual", "swap"}) {
      // A check bound to one of them needs only that one.
      if (check != nullptr && !check->source.empty() && check->source != source) continue;
      std::string message;
      run(source, message);
      node_ptr section;
      if (parse_memory(source, message, section)) {
        memory->add(section);
      } else {
        failed(source, message);
      }
    }
    return memory;
  }
  if (name == "system") {
    std::string message;
    run("uptime", message);
    double uptime = 0;
    const bool have_uptime = parse_uptime(message, uptime);
    if (!have_uptime) failed("uptime", message);
    return build_system(src.os ? src.os() : os_facts(), src.host_name, src.options, src.now, have_uptime ? &uptime : nullptr);
  }
  if (name == "user") {
    std::string message;
    run("user", message);
    std::vector<std::string> users;
    if (parse_users(message, users)) return build_user(users);
    failed("user", message);
    return std::make_shared<parent_node>("user");
  }
  return {};
}

node_ptr build_root(const tree_sources &src) {
  const auto root = std::make_shared<parent_node>("root");
  for (const char *name : {"cpu", "memory", "user", "system"}) {
    int status = 0;
    std::string error;
    root->add(build_section(name, src, nullptr, status, error));
  }
  return root;
}

}  // namespace ncpa
