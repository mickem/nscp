// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_nodes.hpp"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>
#include <memory>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <str/no_locale.hpp>
#include <tuple>
#include <utility>

namespace ncpa {

const char *const kImproperRange = "Improper warning/critical format.";

namespace sh = modern_filter::shorthand;

namespace {

// Separates the rows of the lists the queries are asked for. Neither a core
// name, a number nor a user name contains it.
const char *const kRowSeparator = ",";
// The lists whose fields are free text - a service description, a command
// line, a mount point - are separated by the ASCII unit and record
// separators. Those are not expected in the text, but nothing stops one: a
// Linux command line is any bytes the process was started with. So a row
// that does not split into its fields is skipped, rather than the list.
const char kField = '\x1f';
const char *const kRecordSeparator = "\x1e";

std::string record(const std::vector<std::string> &keywords, const std::string &separator = std::string(1, kField)) {
  std::string out;
  for (const std::string &k : keywords) {
    if (!out.empty()) out += separator;
    out += "%(" + k + ")";
  }
  return out;
}

// `separator`, made unguessable with `token` when there is one.
std::string with_token(const std::string &separator, const std::string &token) { return token.empty() ? separator : separator + token + separator; }

std::vector<std::string> split_at(const std::string &text, const std::string &separator) {
  std::vector<std::string> out;
  std::string::size_type begin = 0;
  for (std::string::size_type end; (end = text.find(separator, begin)) != std::string::npos; begin = end + separator.size()) {
    out.push_back(text.substr(begin, end - begin));
  }
  out.push_back(text.substr(begin));
  return out;
}

// "<count>:<records>": the rows of a record list, each split into its fields.
// False when the message is not that. A row with another number of fields
// than `fields` is left out - unless `rest_in_last` and it has more, when the
// last field (a command line) takes the rest of the row, separators and all.
// A separator inside a value can also split one row in two, so the list may
// have more rows than `count`, but never fewer. `token` is the one the
// separators of the query were made with.
bool split_records(const std::string &message, const std::size_t fields, std::vector<std::vector<std::string> > &out, const bool rest_in_last = false,
                   std::size_t *total = nullptr, const std::string &token = std::string()) {
  out.clear();
  const std::string field = with_token(std::string(1, kField), token);
  const std::string::size_type colon = message.find(':');
  if (colon == std::string::npos) return false;
  unsigned long long count = 0;
  if (!str::no_locale::parse_unsigned(boost::algorithm::trim_copy(message.substr(0, colon)), count)) return false;
  if (total != nullptr) *total = static_cast<std::size_t>(count);
  const std::string list = message.substr(colon + 1);
  std::vector<std::string> rows;
  if (!list.empty()) rows = split_at(list, with_token(kRecordSeparator, token));
  for (const std::string &row : rows) {
    std::vector<std::string> f = split_at(row, field);
    if (rest_in_last && f.size() > fields) {
      for (std::size_t i = fields; i < f.size(); ++i) f[fields - 1] += field + f[i];
      f.resize(fields);
    }
    if (f.size() == fields) out.push_back(f);
  }
  return rows.size() >= count;
}

// A value for a filter expression, quoted. Refused when it holds the quote.
bool quoted(const std::string &v, std::string &out) {
  if (v.find('\'') != std::string::npos) return false;
  out = "'" + v + "'";
  return true;
}

// A number as Python's str() writes a float rounded to two decimals ("0.0",
// "0.21", "12.5"): NCPA prints some values with %s.
std::string python_float(const double v) {
  std::string out = str::no_locale::fixed(v, 2);
  if (out.back() == '0') out.pop_back();
  return out;
}

// Text for a check line: a | would start the perfdata, and a control
// character could start a line of its own. Any user names their processes.
std::string line_text(std::string text) {
  for (char &c : text) {
    if (c == '|') c = '/';
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
  }
  return text;
}

// The `values` of request parameter `key`, in order.
std::vector<std::string> param_values(const request_params &params, const std::string &key) {
  std::vector<std::string> out;
  for (const auto &p : params) {
    if (p.first == key) out.push_back(p.second);
  }
  return out;
}

std::string param_value(const request_params &params, const std::string &key) {
  const std::vector<std::string> v = param_values(params, key);
  return v.empty() ? std::string() : v.front();
}

// NCPA reads a parameter as true for any of these.
bool param_true(const request_params &params, const std::string &key) {
  const std::string v = boost::algorithm::to_lower_copy(boost::algorithm::trim_copy(param_value(params, key)));
  return v == "yes" || v == "true" || v == "t" || v == "on" || v == "1";
}

// The number a request gives for `key`: false when it is no number, `given`
// false when it is not in the request (or empty, which NCPA ignores).
bool param_number(const request_params &params, const std::string &key, bool &given, double &out) {
  const std::string text = boost::algorithm::trim_copy(param_value(params, key));
  given = !text.empty();
  return !given || (str::no_locale::parse_double(text, out) && std::isfinite(out));
}

// `keyword` matched against each of `values` the way NCPA's `match` asks:
// exactly (the default), as a substring (search) or as a regular expression.
bool match_expression(const std::string &keyword, const std::vector<std::string> &values, const std::string &match, std::string &out, std::string &error) {
  std::string op = "=";
  if (match == "search") {
    op = "like";
  } else if (match == "regex") {
    op = "regexp";
  } else if (!match.empty()) {
    error = "UNKNOWN: match=" + match + " is not supported: use search or regex, or leave it out for an exact match.";
    return false;
  }
  std::vector<std::string> terms;
  for (const std::string &v : values) {
    std::string q;
    if (!quoted(v, q)) {
      error = "UNKNOWN: A name with a single quote in it is not supported: " + v;
      return false;
    }
    terms.push_back(keyword + " " + op + " " + q);
  }
  out = terms.size() == 1 ? terms.front() : "(" + boost::algorithm::join(terms, " or ") + ")";
  return true;
}

// A number as a check rendered it. Every value the queries ask for is a whole,
// non-negative number (percentages, bytes under decimals=0, seconds), so
// anything else means the check answered in a shape this does not read.
// `unit` is a suffix the check appends (check_memory's "B" under byte-unit=B,
// check_uptime's "s" under max-unit=s).
bool parse_number(std::string text, double &out, const char unit = '\0') {
  boost::algorithm::trim(text);
  if (unit != '\0' && !text.empty() && text.back() == unit) text.pop_back();
  unsigned long long whole = 0;
  if (!str::no_locale::parse_unsigned(text, whole)) return false;
  out = static_cast<double>(whole);
  return true;
}

// A rate, which a check may give with decimals. It is shown as a whole number.
bool parse_rate(const std::string &text, double &out) {
  double rate = 0;
  if (!str::no_locale::parse_double(boost::algorithm::trim_copy(text), rate) || rate < 0) return false;
  out = std::round(rate);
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

// A counter since boot, which `delta` shows the measured rate of.
std::shared_ptr<leaf_node> counter_leaf(const std::string &name, const counter &c, const std::string &unit) {
  const auto out = leaf(name, values_type{as_int(c.total)}, unit);
  out->set_rates(values_type{as_int(c.rate)});
  return out;
}

// memory/virtual or memory/swap from its numbers, in bytes. The percentage is
// computed rather than read: NCPA's `percent` is the used share rounded to one
// decimal, as psutil rounds it. `available` is shown on memory/virtual only.
node_ptr memory_node(const std::string &name, const double total, const double free, const double used, const double available,
                     const swap_totals *swapped = nullptr) {
  const double percent = total > 0 ? std::round((1000.0 * used) / total) / 10.0 : 0;
  const auto out = std::make_shared<runnable_parent_node>(name, "percent", "%");
  // Child order is the order the secondary values appear in the check line, so
  // it is part of the output contract, not an implementation detail.
  if (name == "virtual") {
    out->set_custom_output("Memory usage was");
    // NCPA sets this on memory/virtual only; see
    // https://github.com/NagiosEnterprises/ncpa/issues/783.
    out->set_add_primary_to_perfdata(true);
    out->add(leaf("available", values_type{as_int(available)}, "B"));
    out->add(leaf("total", values_type{as_int(total)}, "B"));
    out->add(leaf("percent", values_type{value::from_double(percent)}, "%"));
    out->add(leaf("free", values_type{as_int(free)}, "B"));
    out->add(leaf("used", values_type{as_int(used)}, "B"));
  } else {
    out->set_custom_output("Swap usage was");
    out->set_include({"total", "used", "free", "percent"});
    out->add(leaf("used", values_type{as_int(used)}, "B"));
    if (swapped != nullptr) {
      out->add(leaf("swapped_out", values_type{as_int(swapped->out)}, "B"));
      out->add(leaf("swapped_in", values_type{as_int(swapped->in)}, "B"));
    }
    out->add(leaf("total", values_type{as_int(total)}, "B"));
    out->add(leaf("percent", values_type{value::from_double(percent)}, "%"));
    out->add(leaf("free", values_type{as_int(free)}, "B"));
  }
  return out;
}

// Whether a request for `path` shows the part of the tree named `name` at
// `depth`: it stops above it, or goes through it.
bool under(const std::vector<std::string> &path, const std::size_t depth, const std::string &name, const std::string &other = std::string()) {
  return path.size() <= depth || path[depth] == name || (!other.empty() && path[depth] == other);
}

// What a check request on a node is judged by: the query and its keyword.
struct target {
  std::string source;
  sh::spec spec;
  // A byte value, whose thresholds are in the `units` the request scales to.
  bool bytes;
  // A counter whose rate the collector measures: under `delta` the keyword is
  // the rate's, so a threshold still means what it says.
  bool rate = false;
  // The disk or interface the check is about.
  std::string subject;
  // A size keyword that reads a bare number as a percentage of the total
  // (check_drivesize's used, user_free and size, check_memory's and
  // check_pagefile's used and free), so a bound in bytes says B.
  bool bare_is_percent = false;
};

// A counter as the tree serves it: NCPA's name, the keyword of its total since
// boot, and that of its rate.
struct counter_keywords {
  const char *child;
  const char *total;
  const char *rate;
  bool bytes;
};

// check_network's, in the order interface_row has them. The two system modules
// spell some of the rates differently.
const std::vector<counter_keywords> &network_counters_of(const platform os) {
  static const auto make = [](const char *packets_sent, const char *packets_received) {
    return std::vector<counter_keywords>{
        {"bytes_sent", "sent_total", "sent", true},
        {"bytes_recv", "received_total", "received", true},
        {"packets_sent", "sent_packets_total", packets_sent, false},
        {"packets_recv", "received_packets_total", packets_received, false},
        {"errin", "rx_errors", "errors_in", false},
        {"errout", "tx_errors", "errors_out", false},
        {"dropin", "rx_dropped", "discards_in", false},
        {"dropout", "tx_dropped", "discards_out", false},
    };
  };
  static const std::vector<counter_keywords> windows = make("packets_out", "packets_in");
  static const std::vector<counter_keywords> posix = make("sent_packets", "received_packets");
  return os == platform::windows ? windows : posix;
}

// check_disk_io's, in the order disk_io_row has them. Nothing measures the
// rate of the three times.
const std::vector<counter_keywords> &disk_io_counters() {
  static const std::vector<counter_keywords> counters = {
      {"read_bytes", "read_bytes_total", "read_bytes_per_sec", true},
      {"write_bytes", "write_bytes_total", "write_bytes_per_sec", true},
      {"read_count", "reads_total", "reads_per_sec", false},
      {"write_count", "writes_total", "writes_per_sec", false},
      {"read_time", "read_time_total", nullptr, false},
      {"write_time", "write_time_total", nullptr, false},
      {"busy_time", "busy_time_total", nullptr, false},
  };
  return counters;
}

// The keywords a list of counters is asked for by: the totals, then the rates.
void append_counters(const std::vector<counter_keywords> &counters, std::vector<std::string> &keywords) {
  for (const counter_keywords &c : counters) keywords.emplace_back(c.total);
  for (const counter_keywords &c : counters) {
    if (c.rate != nullptr) keywords.emplace_back(c.rate);
  }
}

bool find_target(const std::vector<std::string> &path, const platform os, const bool delta, target &out) {
  const auto set = [&out](const std::string &source, const sh::spec &s, const bool bytes, const bool bare_is_percent = false) {
    out.source = source;
    out.spec = s;
    out.bytes = bytes;
    out.bare_is_percent = bare_is_percent;
    return true;
  };
  const auto set_counter = [&](const std::string &source, const std::vector<counter_keywords> &counters, const std::string &child) {
    for (const counter_keywords &c : counters) {
      if (child != c.child) continue;
      out.rate = c.rate != nullptr;
      return set(source, sh::spec(delta && out.rate ? c.rate : c.total, sh::above), c.bytes);
    }
    return false;
  };
  if (path.size() == 4 && path[0] == "disk" && path[1] == "physical" && os != platform::windows) {
    out.subject = path[2];
    return set_counter("disk_io", disk_io_counters(), path[3]);
  }
  if ((path.size() == 3 || path.size() == 4) && path[0] == "disk" && path[1] == "logical") {
    // check_drivesize's keywords. The mount point's own check is on its
    // primary child, the used share.
    out.subject = path[2];
    const std::string child = path.size() == 3 ? "used_percent" : path[3];
    if (child == "used_percent") return set("disk", sh::spec("used", sh::above, sh::unit_percent), false);
    if (child == "used") return set("disk", sh::spec("used", sh::above), true, true);
    if (child == "free") return set("disk", sh::spec("user_free", sh::above), true, true);
    if (child == "total") return set("disk", sh::spec("size", sh::above), true, true);
    if (child == "inodes") return set("disk", sh::spec("inodes_total", sh::above), false);
    if (child == "inodes_used") return set("disk", sh::spec("inodes_used", sh::above), false);
    if (child == "inodes_free") return set("disk", sh::spec("inodes_free", sh::above), false);
    if (child == "inodes_used_percent") return set("disk", sh::spec("inodes_used_pct", sh::above, sh::unit_percent_number), false);
    return false;
  }
  if ((path.size() == 2 || path.size() == 3) && path[0] == "interface") {
    // check_network's keywords. The interface's own check is on its primary
    // child, bytes_sent.
    out.subject = path[1];
    return set_counter("interface", network_counters_of(os), path.size() == 2 ? "bytes_sent" : path[2]);
  }
  // The count of the processes the request selects.
  if (path.size() == 1 && path[0] == "processes") return set("process", sh::spec("count", sh::above), false);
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
    // on its primary child, the used share. Off Windows memory/virtual reads
    // two of check_memory's rows: `free` is the physical one's (MemFree), and
    // everything else the available one's, as psutil computes them.
    if (path[1] == "virtual" && os != platform::windows) out.subject = path.size() == 3 && path[2] == "free" ? "physical" : "available";
    if (path.size() == 2 || path[2] == "percent") return set(path[1], sh::spec("used", sh::above, sh::unit_percent), false);
    if (path[2] == "used") return set(path[1], sh::spec("used", sh::above), true, true);
    // size is a plain number of bytes.
    if (path[2] == "total") return set(path[1], sh::spec("size", sh::above), true);
    if (path[1] == "swap" && os != platform::windows) {
      if (path[2] == "swapped_in") return set("swap_io", sh::spec("swap_in_total_bytes", sh::above), true);
      if (path[2] == "swapped_out") return set("swap_io", sh::spec("swap_out_total_bytes", sh::above), true);
    }
    if (path[2] == "free" || (path[2] == "available" && path[1] == "virtual")) return set(path[1], sh::spec("free", sh::above), true, true);
    return false;
  }
  if (path.size() == 2 && path[0] == "system" && path[1] == "uptime") return set("uptime", sh::spec("uptime", sh::above, sh::unit_seconds), false);
  if (path.size() == 2 && path[0] == "user" && (path[1] == "count" || path[1] == "countlist")) return set("user", sh::spec("count", sh::above), false);
  return false;
}

// Multiply the bounds of a range, round them to whole numbers when `whole`,
// and append `suffix` to each, keeping its shape.
bool scale_range(const std::string &text, const double factor, const std::string &suffix, const bool whole, std::string &out) {
  sh::detail::range r;
  if (!sh::detail::parse_range(text, r)) return false;
  const auto scale = [factor, &suffix, whole](const std::string &bound, std::string &scaled) {
    // A bound as typed, so a fraction ("-u G -w 1.5") is as good as NCPA's
    // float(warning). Not std::stod: the agent runs setlocale(LC_ALL, ""), and
    // a Swedish stod stops at the '.'.
    double v = 0;
    if (!str::no_locale::parse_double(bound, v)) return false;
    scaled = sh::detail::render_number(whole ? std::round(v * factor) : v * factor) + suffix;
    return true;
  };
  std::string start = r.start, end = r.end;
  if (!start.empty() && start != "~" && !scale(r.start, start)) return false;
  if (!end.empty() && !scale(r.end, end)) return false;
  out = (r.inside ? "@" : "") + (r.has_colon ? start + ":" : std::string()) + end;
  return true;
}

void read_string(const PB::Facts::Object &object, const std::string &key, std::string &out) {
  for (const PB::Facts::Field &field : object.fields()) {
    if (field.key() == key && field.value().kind_case() == PB::Facts::Value::kStringValue) out = field.value().string_value();
  }
}

// A positive whole number, whichever of the two integer kinds it was written as.
void read_number(const PB::Facts::Object &object, const std::string &key, long long &out) {
  for (const PB::Facts::Field &field : object.fields()) {
    if (field.key() != key) continue;
    if (field.value().kind_case() == PB::Facts::Value::kIntValue) out = field.value().int_value();
    if (field.value().kind_case() == PB::Facts::Value::kUintValue) out = static_cast<long long>(field.value().uint_value());
  }
}

const PB::Facts::Object *find_object(const PB::Facts::Object &object, const std::string &key) {
  for (const PB::Facts::Field &field : object.fields()) {
    if (field.key() == key && field.value().kind_case() == PB::Facts::Value::kObjectValue) return &field.value().object_value();
  }
  return nullptr;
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
  read_string(os, "name", out.name);
  read_string(os, "kernel_build", out.kernel_build);
  if (const PB::Facts::Object *zone = find_object(os, "timezone")) {
    read_string(*zone, "standard", out.zone_standard);
    read_string(*zone, "daylight", out.zone_daylight);
  }
  if (const PB::Facts::Object *release = find_object(os, "release")) {
    for (const char *key : {"name", "id", "pretty_name", "version", "version_id", "version_codename", "id_like"}) {
      std::string v;
      read_string(*release, key, v);
      if (!v.empty()) out.release.emplace_back(key, v);
    }
  }
  return out;
}

volume_map parse_volume_facts(const std::string &envelope) {
  volume_map out;
  PB::Facts::FactsResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) return out;
  const PB::Facts::FactsResponseMessage::Response &payload = message.payload(0);
  if (!payload.has_facts() || payload.facts().kind_case() != PB::Facts::Value::kListValue) return out;
  for (const PB::Facts::Value &record : payload.facts().list_value().values()) {
    if (record.kind_case() != PB::Facts::Value::kObjectValue) continue;
    std::string id;
    volume_facts v;
    read_string(record.object_value(), "id", id);
    read_string(record.object_value(), "type", v.type);
    read_string(record.object_value(), "options", v.options);
    read_number(record.object_value(), "max_file_length", v.max_file_length);
    read_number(record.object_value(), "max_path_length", v.max_path_length);
    if (!id.empty()) out[id] = v;
  }
  return out;
}

bool range_expression(const std::string &range, const sh::spec &s, const double factor, std::string &out, const std::string &suffix, const bool whole) {
  if (range.empty()) {
    out = "none";
    return true;
  }
  std::string text = boost::algorithm::trim_copy(range);
  if (text.size() > 1 && text[0] == ':') text.erase(0, 1);
  if ((factor != 1.0 || !suffix.empty() || whole) && !scale_range(text, factor, suffix, whole, text)) return false;
  std::string error;
  return sh::detail::expand_range(s, text, out, error);
}

bool bind_check(const std::vector<std::string> &path, const request_options &opts, bound_check &out, std::string &error, const platform os) {
  out = bound_check();
  // services and processes are checks with or without thresholds: their
  // status comes from the check that lists what the request selects. NCPA's
  // service check takes no thresholds and ignores them.
  if (path.size() == 1 && path[0] == "services") {
    out.source = "service";
    return true;
  }
  if (path.size() == 1 && path[0] == "processes" && opts.warning.empty() && opts.critical.empty()) {
    out.source = "process";
    return true;
  }
  if (opts.warning.empty() && opts.critical.empty()) {
    // A disk or interface check without thresholds still lists only its own
    // row, so another one that cannot be read does not decide its status.
    target t{std::string(), sh::spec(std::string(), sh::above), false, false, std::string()};
    if (find_target(path, os, opts.delta, t) && !t.subject.empty()) {
      out.source = t.source;
      out.subject = t.subject;
    }
    return true;
  }
  target t{std::string(), sh::spec(std::string(), sh::above), false, false, std::string()};
  if (!find_target(path, os, opts.delta, t)) {
    // system/time is the one number no check measures. Everything else
    // without a target is a text node (the renderer answers NCPA's "could not
    // convert string to float"), a node without a check of its own, or one
    // that does not exist - each answered by the tree as NCPA answers it.
    if (path.size() == 2 && path[0] == "system" && path[1] == "time") {
      error = "UNKNOWN: Thresholds on system/time are not supported: no check measures it.";
      return false;
    }
    if (path.size() == 3 && path[0] == "interface" && path[2] == "status") {
      error = "UNKNOWN: Thresholds on " + boost::algorithm::join(path, "/") + " are not supported: no check measures it as a number.";
      return false;
    }
    return true;
  }
  const std::string aggregate = boost::algorithm::to_lower_copy(opts.aggregate);
  // NCPA judges the value after it changed it; the check judges what it
  // measured. Only avg has a row of its own (check_cpu's `total`); a byte or
  // count node holds one value, which every aggregate leaves alone.
  const bool aggregated = (aggregate == "max" || aggregate == "min" || aggregate == "sum") && path[0] == "cpu" && path[1] != "count";
  if ((opts.delta && !t.rate) || aggregated) {
    error = "UNKNOWN: Thresholds on " + (opts.delta ? std::string("delta") : "aggregate=" + aggregate) + " values are not supported (" +
            boost::algorithm::join(path, "/") + "). Leave out -w/-c, or the " + (opts.delta ? "delta" : "aggregate") + " option.";
    return false;
  }
  // NCPA's `units` factor for a byte value; 1 for none (and for B, which only
  // truncates).
  double factor = 1.0;
  std::string prefix;
  if (t.bytes && opts.unit.empty()) byte_scale(opts.units, factor, prefix);
  // A bound in bytes is a whole number of them, which every keyword parses
  // ("-u Gi -w 0.0001" is 107374 bytes), and says B where a bare number would
  // be a percentage ("used > 8" is 8 %).
  const std::string suffix = t.bare_is_percent ? "B" : "";
  if (!range_expression(opts.warning, t.spec, factor, out.warning, suffix, t.bytes) ||
      !range_expression(opts.critical, t.spec, factor, out.critical, suffix, t.bytes)) {
    error = kImproperRange;
    return false;
  }
  out.source = t.source;
  out.subject = t.subject;
  if (out.source == "virtual" && !out.subject.empty()) {
    // Only the row the node reads decides the status.
    for (std::string *expression : {&out.warning, &out.critical}) {
      if (*expression != "none") *expression = "type = '" + out.subject + "' and (" + *expression + ")";
    }
  }
  if (out.source == "cpu" && aggregate == "avg" && path[1] != "count") out.source = "cpu_total";
  return true;
}

query source_query(const std::string &source, const bound_check *check, const std::string &select, const platform os) {
  const bool bound = check != nullptr && check->source == source;
  query q;
  const auto thresholds = [&]() {
    q.arguments.push_back("warning=" + (bound ? check->warning : std::string("none")));
    q.arguments.push_back("critical=" + (bound ? check->critical : std::string("none")));
  };
  const auto list_syntax = [&](const std::string &top, const std::string &detail, const char *separator = kRowSeparator) {
    q.arguments.push_back("top-syntax=" + top);
    q.arguments.push_back("detail-syntax=" + detail);
    q.arguments.push_back(std::string("list-separator=") + separator);
  };
  // A list of records, "<count>:<record><RS><record>...", which reads the
  // same when nothing matched ("0:") and keeps a threshold on the count
  // working then.
  const auto records = [&](const std::vector<std::string> &keywords) {
    list_syntax("%(count):%(list)", record(keywords), kRecordSeparator);
    q.arguments.push_back("empty-syntax=0:");
    q.arguments.push_back("empty-state=ignored");
  };
  const std::string filter = "filter=" + (select.empty() ? std::string("none") : select);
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
    // every platform. On Windows the physical row's free memory is what psutil
    // calls available; elsewhere that is the available row (MemAvailable on
    // Linux), and psutil's `free` the physical row's.
    q.command = source == "virtual" ? "check_memory" : "check_pagefile";
    if (source == "virtual" && os != platform::windows) {
      q.arguments.push_back("type=available");
      q.arguments.push_back("type=physical");
      thresholds();
      list_syntax("%(list)", "%(type)|%(size)|%(used)|%(free)");
    } else {
      q.arguments.push_back(source == "virtual" ? "type=physical" : "filter=name = 'total'");
      thresholds();
      list_syntax("%(list)", "%(size)|%(used)|%(free)");
    }
    // Whole bytes, so the renderer can scale them as NCPA would (`units`).
    q.arguments.push_back("byte-unit=B");
    q.arguments.push_back("decimals=0");
  } else if (source == "uptime") {
    q.command = "check_uptime";
    thresholds();
    list_syntax("%(list)", "%(uptime)");
    // Seconds, not "1w 2d 16:13".
    q.arguments.push_back("max-unit=s");
  } else if (source == "disk") {
    q.command = "check_drivesize";
    if (os == platform::windows) {
      q.arguments.push_back("drive=*");
    } else {
      // Every mount, as NCPA lists them (psutil's all partitions), less the
      // types NCPA leaves out, which check_drivesize then never looks into:
      // on macOS that keeps the APFS volumes drive=* hides, such as
      // /System/Volumes/Data, where the user's files are.
      q.arguments.push_back("drive=all-mounts");
      for (const std::string &type : excluded_filesystems()) q.arguments.push_back("exclude-type=" + type);
    }
    // check_drivesize's own default, which a filter replaces: an empty DVD
    // drive or card reader is not a disk.
    q.arguments.push_back("filter=mounted = 1" + (select.empty() ? std::string() : " and " + select));
    thresholds();
    // free is the space left to users, as psutil's disk_usage() reports it.
    // psutil names a Windows disk by its drive ("C:\\"), which is what
    // device_name shows there; check_drivesize's name is the volume label.
    if (os == platform::windows) {
      records({"drive", "filesystem", "size", "used", "user_free"});
    } else {
      records({"drive", "name", "filesystem", "size", "used", "user_free", "inodes_total", "inodes_used", "inodes_free"});
    }
    q.arguments.push_back("byte-unit=B");
    q.arguments.push_back("decimals=0");
  } else if (source == "disk_io") {
    q.command = "check_disk_io";
    // The `_Total` row is the sum of the others, which NCPA does not have.
    q.arguments.push_back("filter=name != '_Total'" + (select.empty() ? std::string() : " and " + select));
    thresholds();
    std::vector<std::string> keywords = {"name"};
    append_counters(disk_io_counters(), keywords);
    records(keywords);
  } else if (source == "swap_io") {
    q.command = "check_swap_io";
    // The totals alone, which take no time to measure.
    q.arguments.push_back("rates=false");
    thresholds();
    list_syntax("%(list)", "%(swap_in_total_bytes)|%(swap_out_total_bytes)");
  } else if (source == "interface") {
    q.command = "check_network";
    // The `total` row is the sum of the others, which NCPA does not have.
    q.arguments.push_back("filter=is_total = 0" + (select.empty() ? std::string() : " and " + select));
    thresholds();
    std::vector<std::string> keywords = {"name"};
    append_counters(network_counters_of(os), keywords);
    keywords.push_back("link_status");
    if (os == platform::windows) keywords.push_back("net_connection_id");
    records(keywords);
  } else if (source == "service") {
    q.command = "check_service";
    q.arguments.push_back(filter);
    thresholds();
    if (os == platform::windows) {
      records({"name", "state"});
    } else {
      // NCPA's "running" is systemd's active state with any sub state but dead.
      records({"name", "active", "sub_state"});
    }
  } else if (source == "process") {
    process_scope scope;
    scope.details = !bound;
    return process_query(check, select, scope, os);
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

namespace {
// psutil's vms: the address space, but on Windows the memory committed. The
// address space there counts what a process only reserved, often terabytes.
const char *vms_keyword(const platform os) { return os == platform::windows ? "pagefile" : "virtual"; }

// What check_process is asked for per process. The free text comes last: a
// command line, and off Windows a file name too, can hold the separators.
std::vector<std::string> process_keywords(const platform os, const bool details) {
  std::vector<std::string> out = {"pid", "username", "cpu_pct", "memory_pct", vms_keyword(os), "rss"};
  // psutil names an owner without an account by its uid.
  if (os != platform::windows) out.push_back("uid");
  out.push_back("exe");
  if (details) {
    out.push_back("filename");
    out.push_back("command_line");
  }
  return out;
}
}  // namespace

query process_query(const bound_check *check, const std::string &select, const process_scope &scope, const platform os) {
  const bool bound = check != nullptr && check->source == "process";
  query q;
  q.command = "check_process";
  q.arguments.push_back("filter=" + (select.empty() ? std::string("none") : select));
  q.arguments.push_back("warning=" + (bound ? check->warning : std::string("none")));
  q.arguments.push_back("critical=" + (bound ? check->critical : std::string("none")));
  // psutil lists the System Idle Process (pid 0), which check_process leaves
  // out unless asked.
  if (os == platform::windows) q.arguments.push_back("scan-idle=true");
  if (scope.owner) q.arguments.push_back("resolve-owner=true");
  if (scope.cpu) q.arguments.push_back("delta=true");
  q.arguments.push_back("top-syntax=%(count):%(list)");
  q.arguments.push_back("detail-syntax=" + record(process_keywords(os, scope.details), with_token(std::string(1, kField), scope.token)));
  q.arguments.push_back("list-separator=" + with_token(kRecordSeparator, scope.token));
  q.arguments.push_back("empty-syntax=0:");
  q.arguments.push_back("empty-state=ignored");
  q.arguments.push_back("byte-unit=B");
  q.arguments.push_back("decimals=0");
  return q;
}

bool core_index(const std::string &name, long &index) {
  unsigned long long parsed = 0;
  if (!str::no_locale::parse_unsigned(nscapi::metrics::core_label(name), parsed) ||
      parsed > static_cast<unsigned long long>((std::numeric_limits<long>::max)()))
    return false;
  index = static_cast<long>(parsed);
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
  // NCPA reports cpu/{user,system,idle} as the CPU time since boot
  // (psutil.cpu_times(), seconds that NCPA labels "ms"); check_cpu measures the same quantities as a share of
  // its window, and that is what these report - with a "%" unit that says so.
  cpu->add(leaf("idle", std::move(idle), "%", false));
  cpu->add(leaf("percent", std::move(load), "%", false));
  cpu->add(leaf("system", std::move(system), "%", false));
  cpu->add(leaf("user", std::move(user), "%", false));
  out = cpu;
  return true;
}

bool parse_swap_io(const std::string &message, swap_totals &out) {
  // "<in>|<out>"
  const std::vector<std::string> parts = split(message, "|");
  return parts.size() == 2 && parse_number(parts[0], out.in) && parse_number(parts[1], out.out);
}

bool parse_memory(const std::string &name, const std::string &message, node_ptr &out, const swap_totals *swapped) {
  const auto numbers = [](const std::vector<std::string> &parts, const std::size_t first, double &total, double &used, double &free) {
    return parse_number(parts[first], total, 'B') && parse_number(parts[first + 1], used, 'B') && parse_number(parts[first + 2], free, 'B');
  };
  double total = 0, used = 0, free = 0;
  if (message.find(kRowSeparator) == std::string::npos) {
    // "<size>B|<used>B|<free>B"
    const std::vector<std::string> parts = split(message, "|");
    if (parts.size() != 3 || !numbers(parts, 0, total, used, free)) return false;
    out = memory_node(name, total, free, used, free, swapped);
    return true;
  }
  // "available|<size>B|<used>B|<free>B,physical|<size>B|<used>B|<free>B"
  bool have_available = false, have_physical = false;
  double physical_free = 0;
  for (const std::string &row : split(message, kRowSeparator)) {
    const std::vector<std::string> parts = split(row, "|");
    double t = 0, u = 0, f = 0;
    if (parts.size() != 4 || !numbers(parts, 1, t, u, f)) return false;
    if (parts[0] == "available") {
      total = t;
      used = u;
      free = f;
      have_available = true;
    } else if (parts[0] == "physical") {
      physical_free = f;
      have_physical = true;
    }
  }
  if (!have_available || !have_physical) return false;
  out = memory_node(name, total, physical_free, used, free);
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

std::string disk_name(const std::string &drive) {
  std::string out;
  for (const char c : drive) {
    if (c == '/' || c == '\\') {
      if (out.empty() || out.back() != '|') out += '|';
    } else {
      out += c;
    }
  }
  return out;
}

// NCPA's exclude_fs_types default.
const std::vector<std::string> &excluded_filesystems() {
  static const std::vector<std::string> excluded = {"aufs",      "autofs",   "binfmt_misc", "cifs",     "cgroup",  "configfs",   "debugfs",
                                                    "devpts",    "devtmpfs", "encryptfs",   "efivarfs", "fuse",    "fusectl",    "hugetlbfs",
                                                    "mqueue",    "nfs",      "overlayfs",   "proc",     "pstore",  "rpc_pipefs", "securityfs",
                                                    "selinuxfs", "smb",      "sysfs",       "tmpfs",    "tracefs", "nfsd",       "xenfs"};
  return excluded;
}

bool excluded_filesystem(const std::string &filesystem) {
  // A type such as "fuse.lxcfs" is matched by what comes before the dot, as
  // NCPA matches it.
  const std::string type = filesystem.substr(0, filesystem.find('.'));
  const std::vector<std::string> &excluded = excluded_filesystems();
  return std::find(excluded.begin(), excluded.end(), type) != excluded.end();
}

bool parse_disks(const std::string &message, std::vector<disk_row> &rows, const platform os) {
  const bool windows = os == platform::windows;
  const std::size_t fields = windows ? 5 : 9;
  std::vector<std::vector<std::string> > records;
  if (!split_records(message, fields, records)) return false;
  rows.clear();
  for (const auto &f : records) {
    // Windows has no device name apart from the drive.
    const std::size_t at = windows ? 1 : 2;
    disk_row r;
    r.drive = f[0];
    // A mount with no device (cgroup2, a tmpfs) says "none" in the mount
    // table; psutil, and so NCPA, shows that as "".
    r.device = windows ? f[0] : f[1] == "none" ? std::string() : f[1];
    r.filesystem = f[at];
    if (!parse_number(f[at + 1], r.size, 'B') || !parse_number(f[at + 2], r.used, 'B') || !parse_number(f[at + 3], r.free, 'B')) continue;
    // Not every file system counts inodes sensibly (a 9p share reports a
    // negative number used): such a disk is listed without its inode values.
    if (!windows && (!parse_number(f[6], r.inodes) || !parse_number(f[7], r.inodes_used) || !parse_number(f[8], r.inodes_free))) {
      r.inodes = r.inodes_used = r.inodes_free = -1;
    }
    rows.push_back(r);
  }
  return true;
}

bool parse_disk_io(const std::string &message, std::vector<disk_io_row> &rows) {
  std::vector<std::vector<std::string> > records;
  // The name, seven totals and four rates.
  if (!split_records(message, 12, records)) return false;
  rows.clear();
  for (const auto &f : records) {
    disk_io_row r;
    r.name = f[0];
    counter *const counters[] = {&r.read_bytes, &r.write_bytes, &r.reads, &r.writes};
    bool ok = parse_number(f[5], r.read_ms) && parse_number(f[6], r.write_ms);
    for (std::size_t i = 0; ok && i < 4; ++i) ok = parse_number(f[1 + i], counters[i]->total) && parse_rate(f[8 + i], counters[i]->rate);
    if (!ok) continue;
    if (!parse_number(f[7], r.busy_ms)) r.busy_ms = -1;
    rows.push_back(r);
  }
  return true;
}

void add_volume_facts(std::vector<disk_row> &rows, const volume_map &volumes, const platform os) {
  for (disk_row &r : rows) {
    const auto it = volumes.find(r.drive);
    if (it == volumes.end()) continue;
    const volume_facts &v = it->second;
    r.opts = v.options;
    if (os == platform::windows && !r.opts.empty()) {
      if (r.opts.compare(0, 2, "ro") == 0) r.opts += ",readonly";
      // A volume mounted in a folder (C:\data\) has no type in psutil.
      if (r.drive.size() <= 3 && !v.type.empty()) r.opts += "," + v.type;
    }
    r.max_file_length = v.max_file_length;
    r.max_path_length = v.max_path_length;
  }
}

node_ptr build_disk(const std::vector<disk_row> &rows, const std::vector<disk_io_row> &physical) {
  const auto logical = std::make_shared<parent_node>("logical");
  for (const disk_row &r : rows) {
    if (excluded_filesystem(r.filesystem)) continue;
    const auto d = std::make_shared<runnable_parent_node>(disk_name(r.drive), "used_percent", "%");
    d->set_custom_output("Used disk space was");
    d->set_include({"total", "used", "free", "used_percent"});
    // The share check_drivesize judges `used > N%` by, rounded as psutil
    // rounds it.
    const double percent = r.size > 0 ? std::round((1000.0 * r.used) / r.size) / 10.0 : 0;
    const auto device = leaf("device_name", values_type{value::from_string(r.device)}, "", false);
    // NCPA's order, which is the order of the check line's secondary values.
    // max_file_length, max_path_length and opts are from the facts, and left
    // out of a disk they do not have.
    d->add(leaf("used_percent", values_type{value::from_double(percent)}, "%"));
    d->add(leaf("used", values_type{as_int(r.used)}, "B"));
    if (r.max_file_length > 0) d->add(leaf("max_file_length", values_type{as_int(static_cast<double>(r.max_file_length))}, ""));
    const bool inodes = r.inodes >= 0;
    if (inodes) d->add(leaf("inodes_used", values_type{as_int(r.inodes_used)}, "inodes"));
    d->add(leaf("free", values_type{as_int(r.free)}, "B"));
    d->add(device);
    if (inodes) {
      d->add(leaf("inodes_free", values_type{as_int(r.inodes_free)}, "inodes"));
      d->add(leaf("inodes", values_type{as_int(r.inodes)}, "inodes"));
    }
    if (!r.filesystem.empty()) d->add(leaf("fstype", values_type{value::from_string(r.filesystem)}, ""));
    d->add(leaf("total", values_type{as_int(r.size)}, "B"));
    if (r.max_path_length > 0) d->add(leaf("max_path_length", values_type{as_int(static_cast<double>(r.max_path_length))}, ""));
    if (!r.opts.empty()) d->add(leaf("opts", values_type{value::from_string(r.opts)}, ""));
    if (inodes) {
      // NCPA rounds this one up, to a whole percent.
      const double ip = r.inodes > 0 ? std::ceil((100.0 * r.inodes_used) / r.inodes) : 0;
      d->add(leaf("inodes_used_percent", values_type{as_int(ip)}, "%"));
    }
    logical->add(d);
  }
  const auto disk = std::make_shared<parent_node>("disk");
  const auto devices = std::make_shared<parent_node>("physical");
  for (const disk_io_row &r : physical) {
    // Not checkable itself, as in NCPA, and in NCPA's order.
    const auto d = std::make_shared<parent_node>(disk_name(r.name));
    d->add(leaf("read_time", values_type{as_int(r.read_ms)}, "ms"));
    d->add(counter_leaf("read_bytes", r.read_bytes, "B"));
    d->add(counter_leaf("write_count", r.writes, "c"));
    d->add(leaf("write_time", values_type{as_int(r.write_ms)}, "ms"));
    d->add(counter_leaf("write_bytes", r.write_bytes, "B"));
    d->add(counter_leaf("read_count", r.reads, "c"));
    if (r.busy_ms >= 0) d->add(leaf("busy_time", values_type{as_int(r.busy_ms)}, "ms"));
    devices->add(d);
  }
  // `mount` (file systems that are not directories) has no source here; it is
  // there, empty, so a walk has NCPA's shape. So is `physical` on Windows,
  // where NCPA lists the drives by number and check_disk_io by letter.
  disk->add(std::make_shared<parent_node>("mount"));
  disk->add(logical);
  disk->add(devices);
  return disk;
}

bool parse_interfaces(const std::string &message, std::vector<interface_row> &rows, const platform os) {
  // The name, the totals, the rates, the link status, and on Windows the
  // connection.
  const std::size_t counters = network_counters_of(os).size();
  const std::size_t link = 1 + 2 * counters;
  const bool windows = os == platform::windows;
  const std::size_t fields = link + (windows ? 2 : 1);
  std::vector<std::vector<std::string> > records;
  if (!split_records(message, fields, records)) return false;
  rows.clear();
  for (const auto &f : records) {
    interface_row r;
    r.id = f[0];
    // NCPA names a Windows interface by its connection ("Ethernet"), which
    // check_network has as net_connection_id; its name is the adapter
    // ("Intel(R) PRO/1000 MT Desktop Adapter"). An adapter without a
    // connection keeps that. A / would split the node path, so it is written
    // | as in a mount point; no Linux interface name holds one.
    r.name = disk_name(windows && !f[link + 1].empty() ? f[link + 1] : f[0]);
    counter *const members[] = {&r.sent, &r.received, &r.sent_packets, &r.received_packets, &r.rx_errors, &r.tx_errors, &r.rx_dropped, &r.tx_dropped};
    bool ok = true;
    for (std::size_t i = 0; ok && i < counters; ++i) ok = parse_number(f[1 + i], members[i]->total) && parse_rate(f[1 + counters + i], members[i]->rate);
    if (!ok) continue;
    r.link_status = f[link];
    rows.push_back(r);
  }
  return true;
}

long long interface_status(const std::string &link_status) {
  // Linux and macOS name the state; Windows gives the number of
  // Win32_NetworkAdapter's NetConnectionStatus: 2 connected, 0 and 3 to 7 the
  // ways not to be. What is left (connecting, authenticating, an adapter
  // without the property) is neither up nor down. Linux's "unknown" is a
  // driver that keeps no operational state (the loopback, tunnels): the
  // kernel lists it as up, and psutil, whose flags NCPA reads, says up.
  if (link_status == "up" || link_status == "unknown" || link_status == "2") return 0;
  if (link_status == "down" || link_status == "0") return 2;
  if (link_status.size() == 1 && link_status[0] >= '3' && link_status[0] <= '7') return 2;
  return 3;
}

node_ptr build_interface(const std::vector<interface_row> &rows) {
  const auto interfaces = std::make_shared<parent_node>("interface");
  for (const interface_row &r : rows) {
    const auto i = std::make_shared<runnable_parent_node>(r.name, "bytes_sent", "");
    // NCPA's order.
    i->add(counter_leaf("packets_sent", r.sent_packets, "packets"));
    i->add(counter_leaf("dropin", r.rx_dropped, "packets"));
    i->add(counter_leaf("bytes_recv", r.received, "B"));
    i->add(counter_leaf("packets_recv", r.received_packets, "packets"));
    i->add(counter_leaf("errin", r.rx_errors, "errors"));
    i->add(counter_leaf("dropout", r.tx_dropped, "packets"));
    i->add(counter_leaf("bytes_sent", r.sent, "B"));
    i->add(counter_leaf("errout", r.tx_errors, "errors"));
    i->add(leaf("status", values_type{value::from_int(interface_status(r.link_status))}, ""));
    interfaces->add(i);
  }
  return interfaces;
}

bool parse_services(const std::string &message, service_states &out, const platform os) {
  const std::size_t fields = os == platform::windows ? 2 : 3;
  std::vector<std::vector<std::string> > records;
  if (!split_records(message, fields, records)) return false;
  out.clear();
  for (const auto &f : records) {
    const bool running = os == platform::windows ? f[1] == "running" : f[1] == "active" && f[2] != "dead";
    out.emplace_back(f[0], running ? "running" : "stopped");
  }
  return true;
}

bool service_selection(const request_params &params, std::string &select, std::string &critical, std::string &error, const platform os) {
  select.clear();
  const std::vector<std::string> names = param_values(params, "service");
  if (!names.empty() && !match_expression("name", names, param_value(params, "match"), select, error)) return false;
  std::vector<std::string> wanted = param_values(params, "status");
  if (wanted.empty()) wanted.push_back("running");
  bool running = false, stopped = false;
  for (const std::string &w : wanted) {
    if (w == "running") {
      running = true;
    } else if (w == "stopped") {
      stopped = true;
    } else {
      error = "UNKNOWN: status=" + w + " is not supported: use running or stopped.";
      return false;
    }
  }
  const bool windows = os == platform::windows;
  const std::string is_running = windows ? "state = 'running'" : "(active = 'active' and sub_state != 'dead')";
  const std::string not_running = windows ? "state != 'running'" : "(active != 'active' or sub_state = 'dead')";
  critical = running && stopped ? "none" : running ? not_running : is_running;
  return true;
}

namespace {

// services: a walk is the services and their states; a check is NCPA's
// service check over the ones the request names.
class services_node : public node {
 public:
  services_node(service_states services, const request_params &params, const int status)
      : node("services"),
        services_(std::move(services)),
        names_(param_values(params, "service")),
        statuses_(param_values(params, "status")),
        match_(param_value(params, "match")),
        status_(status) {
    // A walk narrowed by status= alone keeps the services in those states.
    if (names_.empty() && !statuses_.empty()) {
      service_states kept;
      for (const auto &s : services_) {
        if (std::find(statuses_.begin(), statuses_.end(), s.second) != statuses_.end()) kept.push_back(s);
      }
      services_ = std::move(kept);
    }
  }

  boost::json::value walk_body(const walk_context &) const override {
    boost::json::object out;
    for (const auto &s : services_) out[s.first] = s.second;
    return out;
  }

  check_result run_check(const walk_context &, const render_options &) const override {
    check_result result;
    // NCPA's check looks at the services named, and only those: without a
    // name none are found.
    if (names_.empty() || services_.empty()) {
      result.returncode = 3;
      result.stdout_text = "UNKNOWN: No services found for service names: " + boost::algorithm::join(names_, ", ");
      return result;
    }
    const std::vector<std::string> wanted = statuses_.empty() ? std::vector<std::string>{"running"} : statuses_;
    std::vector<std::string> problems, rest;
    std::vector<std::string> missing = (match_ == "search" || match_ == "regex") ? std::vector<std::string>() : names_;
    for (const auto &s : services_) {
      std::string line = s.first + " is " + s.second;
      if (std::find(wanted.begin(), wanted.end(), s.second) == wanted.end()) {
        problems.push_back(line + " (should be " + boost::algorithm::join(wanted, "") + ")");
      } else {
        rest.push_back(line);
      }
      missing.erase(std::remove(missing.begin(), missing.end(), s.first), missing.end());
    }
    for (const std::string &m : missing) rest.push_back(m + " could not be found");
    // The check judged the states; a name that matched nothing is UNKNOWN,
    // as in NCPA, whatever the others are.
    result.returncode = !missing.empty() ? 3 : status_ == 0 ? 0 : 2;
    problems.insert(problems.end(), rest.begin(), rest.end());
    result.stdout_text = std::string(result.returncode == 0   ? "OK"
                                     : result.returncode == 2 ? "CRITICAL"
                                                              : "UNKNOWN") +
                         ": " + boost::algorithm::join(problems, ", ");
    return result;
  }

 private:
  service_states services_;
  std::vector<std::string> names_, statuses_;
  std::string match_;
  int status_;
};

// processes: a walk is the processes the request selects; a check counts
// them, judged by check_process, and lists them below its line.
class processes_node : public node {
 public:
  processes_node(std::vector<process_row> rows, const request_params &params, const platform os, const long long count)
      : node("processes"), rows_(std::move(rows)), os_(os), count_(count) {
    title_ = "Process count";
    const std::vector<std::string> exes = param_values(params, "exe"), names = param_values(params, "name");
    const std::string combiner = param_value(params, "combiner") == "or" ? "or" : "and";
    // NCPA's title names these filters and not username=, cmd=, mem_rss= or
    // mem_vms=, nor a percentage of 0.
    std::vector<std::string> parts;
    if (!exes.empty()) parts.push_back(" exes named " + boost::algorithm::join(exes, ","));
    if (!names.empty()) parts.push_back(" processes named " + boost::algorithm::join(names, ","));
    const auto percent = [&params, &parts](const std::string &key, const std::string &text) {
      bool given = false;
      double v = 0;
      if (param_number(params, key, given, v) && given && v != 0) parts.push_back(" " + text + " greater than " + str::no_locale::fixed(v, 2) + " %");
    };
    percent("cpu_percent", "CPU usage");
    percent("mem_percent", "Memory Usage");
    if (!parts.empty()) title_ += " for" + boost::algorithm::join(parts, " " + combiner);
    short_output_ = param_true(params, "short_output");
  }

  boost::json::value walk_body(const walk_context &ctx) const override {
    boost::json::array out;
    const auto pair = [](const value &v, const std::string &unit) {
      return boost::json::array{v.is_integer ? boost::json::value(static_cast<std::int64_t>(v.number)) : boost::json::value(v.number), unit};
    };
    for (const process_row &r : rows_) {
      boost::json::object p;
      // NCPA's keys, in its order. A value the check could not read is left
      // out, where NCPA says 0.
      if (!r.username.empty()) p["username"] = r.username;
      if (r.mem_percent) p["mem_percent"] = pair(value::from_double(r.mem_percent.value()), "%");
      p["exe"] = exe_of(r);
      p["name"] = r.name;
      if (r.cpu_percent) p["cpu_percent"] = pair(value::from_double(r.cpu_percent.value()), "%");
      std::string unit;
      if (r.mem_vms) p["mem_vms"] = pair(scaled(r.mem_vms.value(), ctx, unit), unit);
      // psutil may not read a protected process's command line on Windows; a
      // kernel thread has none.
      p["cmd"] = r.cmd.empty() && os_ == platform::windows ? "Unknown" : r.cmd;
      p["pid"] = r.pid;
      if (r.mem_rss) p["mem_rss"] = pair(scaled(r.mem_rss.value(), ctx, unit), unit);
      out.push_back(std::move(p));
    }
    return out;
  }

  check_result run_check(const walk_context &ctx, const render_options &ropts) const override {
    request_options opts = ctx.opts;
    if (opts.title.empty()) opts.title = title_;
    if (opts.perfdata_label.empty()) opts.perfdata_label = "process_count";
    render_options r = ropts;
    r.node_name = name();
    // check_process's own count, which its status is judged on: a command
    // line holding the record separator can make rows that are not processes.
    check_result result = render_check(values_type{value::from_int(count_)}, "", opts, r);
    if (!rows_.empty() && count_ > 0) add_processes(ctx, result);
    return result;
  }

 private:
  // A byte count in the request's units, as NCPA's standard_form scales it.
  static value scaled(const double bytes, const walk_context &ctx, std::string &unit) {
    values_type v{as_int(bytes)};
    unit = "B";
    adjust_scale(v, ctx.opts.units, unit);
    return v.front();
  }

  // A sum over the processes; not known when no process has the value.
  struct total {
    bool known = false;
    bool integer = true;
    double sum = 0;
    void add(const value &v) {
      known = true;
      integer = integer && v.is_integer;
      sum += v.number;
    }
    // As Python's %s and %.2f print it.
    std::string plain() const { return integer ? std::to_string(static_cast<long long>(sum)) : python_float(sum); }
    std::string fixed(const std::string &unit) const { return known ? str::no_locale::fixed(sum, 2) + " " + unit : "Unknown"; }
  };

  // NCPA's long output - a line per process, unless short_output=, and the
  // totals - and its four more perfdata series. The totals are the sums of the
  // values shown, each rounded to two decimals first, as NCPA adds them up. A
  // value the check could not read is Unknown and in no total (NCPA counts
  // it as 0), and a total nothing is known of has no perfdata.
  void add_processes(const walk_context &ctx, check_result &result) const {
    const std::string::size_type bar = result.stdout_text.rfind('|');
    if (bar == std::string::npos) return;
    std::string extra = short_output_ ? "\nShort output enabled, skipping process details.\n"
                                      : "\nProcesses Matched\nPID: Name: Username: Exe: Memory: CPU\n-----------------------------------\n";
    total cpu, memory, vms, rss;
    std::string unit = "B";
    for (const process_row &r : rows_) {
      total row_cpu, row_vms, row_rss;
      std::string row_memory = "Unknown";
      if (r.mem_percent) {
        const value v = value::from_double(r.mem_percent.value());
        memory.add(v);
        row_memory = python_float(v.number) + " %";
      }
      const auto add = [](const value &v, total &row, total &all) {
        row.add(v);
        all.add(v);
      };
      if (r.cpu_percent) add(value::from_double(r.cpu_percent.value()), row_cpu, cpu);
      if (r.mem_vms) add(scaled(r.mem_vms.value(), ctx, unit), row_vms, vms);
      if (r.mem_rss) add(scaled(r.mem_rss.value(), ctx, unit), row_rss, rss);
      if (short_output_) continue;
      extra += std::to_string(r.pid) + ": " + line_text(r.name) + ": " + line_text(r.username) + ": " + row_memory + " (VMS " + row_vms.fixed(unit) + ", RSS " +
               row_rss.fixed(unit) + "): " + row_cpu.fixed("%") + "\n";
    }
    extra += "\nTotal Memory: " + memory.fixed("%") + " (VMS " + vms.fixed(unit) + ", RSS " + rss.fixed(unit) + ")\n";
    extra += "Total CPU: " + cpu.fixed("%") + "\n";
    std::string perfdata;
    const auto series = [&perfdata](const std::string &label, const total &t, const std::string &uom) {
      if (t.known) perfdata += " '" + label + "'=" + t.plain() + uom + ";;;";
    };
    series("cpu", cpu, "%");
    series("memory", memory, "%");
    series("memory_vms", vms, unit);
    series("memory_rss", rss, unit);
    // NCPA cuts the line at its last | and puts the list in between, which is
    // where the two spaces before the perfdata come from.
    result.stdout_text = result.stdout_text.substr(0, bar) + extra + " | " + result.stdout_text.substr(bar + 1) + perfdata;
  }

  // psutil's exe() is the path; NCPA says "Unknown" when the agent may not
  // read it (another user's process whose argv[0] is no path).
  std::string exe_of(const process_row &r) const {
    if (!r.exe.empty()) return r.exe;
    return os_ == platform::windows ? r.name : "Unknown";
  }
  std::vector<process_row> rows_;
  platform os_;
  long long count_;
  std::string title_;
  bool short_output_ = false;
};

}  // namespace

node_ptr build_services(const service_states &services, const request_params &params, const int status) {
  return std::make_shared<services_node>(services, params, status);
}

bool parse_processes(const std::string &message, std::vector<process_row> &rows, const platform os, std::size_t *count, const process_scope &scope) {
  const std::vector<std::string> keywords = process_keywords(os, scope.details);
  std::vector<std::vector<std::string> > records;
  if (!split_records(message, keywords.size(), records, true, count, scope.token)) return false;
  const auto percent = [](const std::string &text, boost::optional<double> &out) {
    double v = 0;
    if (str::no_locale::parse_double(text, v)) out = v;
  };
  const auto size = [](const std::string &text, boost::optional<double> &out) {
    double v = 0;
    if (parse_number(text, v, 'B')) out = v;
  };
  rows.clear();
  for (const auto &f : records) {
    process_row r;
    double pid = 0;
    if (!parse_number(f[0], pid)) continue;
    r.pid = static_cast<long long>(pid);
    r.username = f[1];
    percent(f[2], r.cpu_percent);
    percent(f[3], r.mem_percent);
    size(f[4], r.mem_vms);
    size(f[5], r.mem_rss);
    std::size_t next = 6;
    if (os != platform::windows) {
      const std::string &uid = f[next++];
      if (r.username.empty() && uid != "-1") r.username = uid;
    }
    if (r.username.empty()) r.username = "Unknown";
    r.name = f[next++];
    if (scope.details) {
      r.exe = f[next++];
      r.cmd = f[next];
    }
    rows.push_back(r);
  }
  return true;
}

bool process_selection(const request_params &params, std::string &select, std::string &error, const std::string &units, const platform os) {
  select.clear();
  const std::string match = param_value(params, "match");
  std::vector<std::string> terms;
  std::string term;
  // name is the short name (psutil's name(), check_process's exe), exe the
  // full path (psutil's exe(), check_process's filename).
  static const char *const texts[][2] = {{"exe", "filename"}, {"username", "username"}, {"name", "exe"}, {"cmd", "command_line"}};
  for (const auto &t : texts) {
    const std::vector<std::string> values = param_values(params, t[0]);
    if (values.empty()) continue;
    if (!match_expression(t[1], values, match, term, error)) return false;
    if (os != platform::windows && match.empty() && std::string(t[0]) == "username") {
      // An owner without an account goes by the uid.
      for (const std::string &v : values) {
        if (!v.empty() && v.size() < 11 && boost::algorithm::all(v, boost::algorithm::is_digit())) term += " or (username = '' and uid = " + v + ")";
      }
      term = "(" + term + ")";
    }
    terms.push_back(term);
  }
  // The least a process has to use. A value the check could not read is never
  // enough - except for 0, which every process passes: NCPA has 0 for what it
  // could not read.
  const bool either = param_value(params, "combiner") == "or";
  bool everything = false;
  double factor = 1.0;
  std::string prefix;
  byte_scale(units, factor, prefix);
  const struct {
    const char *key;
    const char *keyword;
    bool bytes;
  } numbers[] = {{"cpu_percent", "cpu_pct", false}, {"mem_percent", "memory_pct", false}, {"mem_rss", "rss", true}, {"mem_vms", vms_keyword(os), true}};
  for (const auto &n : numbers) {
    bool given = false;
    double v = 0;
    if (!param_number(params, n.key, given, v)) {
      error = std::string("UNKNOWN: The processes filter ") + n.key + "= takes a number, not " + param_value(params, n.key) + ".";
      return false;
    }
    if (!given) continue;
    if (v <= 0) {
      if (either) everything = true;
      continue;
    }
    terms.push_back(std::string(n.keyword) + " >= " + (n.bytes ? sh::detail::render_number(std::round(v * factor)) : sh::detail::render_number(v)));
  }
  if (!everything) select = boost::algorithm::join(terms, either ? " or " : " and ");
  return true;
}

node_ptr build_processes(const std::vector<process_row> &rows, const request_params &params, const platform os, const long long count) {
  return std::make_shared<processes_node>(rows, params, os, count < 0 ? static_cast<long long>(rows.size()) : count);
}

namespace {
// What Python's platform.machine() answers, from the arch fact, which spells
// every platform's names one way: AMD64 and ARM64 on Windows, aarch64 on
// Linux. macOS says arm64, as the fact does.
std::string machine_name(const os_facts &os) {
  if (os.family == "windows") {
    if (os.arch == "x86_64") return "AMD64";
    if (os.arch == "arm64") return "ARM64";
    if (os.arch == "arm") return "ARM";
    if (os.arch == "ia64") return "IA64";
    return os.arch;
  }
  if (os.family == "linux" && os.arch == "arm64") return "aarch64";
  return os.arch;
}

// What Python's platform.processor() answers: the CPU's identifier on Windows
// and `uname -p` elsewhere. On Linux that is the machine name or, where the
// distribution's uname does not know it (Debian), nothing; the machine name
// says more.
std::string processor_name(const os_facts &os) {
  if (os.family == "windows" && !os.processor.empty()) return os.processor;
  if (os.family == "darwin") return os.arch == "arm64" ? "arm" : os.arch == "x86_64" ? "i386" : os.arch;
  return machine_name(os);
}

// What Python's platform.release() answers on Windows: its own name for the
// product, by the version it is at least ("10.0.26100" on a server is
// "2025Server"). Empty for a version that cannot be read.
std::string windows_release(const os_facts &os) {
  struct product {
    int major, minor, build;
    const char *name;
  };
  static const product clients[] = {{10, 1, 0, "post11"}, {10, 0, 22000, "11"}, {6, 4, 0, "10"},    {6, 3, 0, "8.1"},
                                    {6, 2, 0, "8"},       {6, 1, 0, "7"},       {6, 0, 0, "Vista"}, {5, 1, 0, "XP"}};
  static const product servers[] = {{10, 1, 0, "post2025Server"}, {10, 0, 26100, "2025Server"}, {10, 0, 20348, "2022Server"}, {10, 0, 17763, "2019Server"},
                                    {6, 4, 0, "2016Server"},      {6, 3, 0, "2012ServerR2"},    {6, 2, 0, "2012Server"},      {6, 1, 0, "2008ServerR2"},
                                    {6, 0, 0, "2008Server"},      {5, 2, 0, "2003Server"}};
  int major = 0, minor = 0, build = 0;
  if (std::sscanf(os.version.c_str(), "%d.%d.%d", &major, &minor, &build) != 3) return "";
  const auto pick = [&](const product *first, const product *last) -> std::string {
    const product *found = std::find_if(first, last, [&](const product &p) { return std::tie(major, minor, build) >= std::tie(p.major, p.minor, p.build); });
    return found == last ? "" : found->name;
  };
  if (os.name.find("Server") != std::string::npos) return pick(std::begin(servers), std::end(servers));
  return pick(std::begin(clients), std::end(clients));
}
}  // namespace

node_ptr build_system(const os_facts &os, const std::string &host_name, const tree_options &options, const double now, const double *uptime) {
  const auto system = std::make_shared<parent_node>("system");
  // NCPA's order. A value no source holds is left out rather than invented:
  // the `os` facts are opt-in.
  const auto text = [&system](const std::string &name, const std::string &v) {
    if (!v.empty()) system->add(leaf(name, values_type{value::from_string(v)}, ""));
  };
  const bool windows = os.family == "windows";
  text("node", host_name);
  text("machine", machine_name(os));
  if (uptime != nullptr) system->add(leaf("uptime", values_type{value::from_double(std::floor(*uptime))}, "s"));
  // platform.version() is the build number on Windows ("10.0.20348") and the
  // kernel build string elsewhere; platform.release() is the product there and
  // the kernel version elsewhere.
  text("version", windows ? os.version : os.kernel_build);
  system->add(leaf("time", values_type{value::from_double(now)}, ""));
  text("release", windows ? windows_release(os) : os.version);
  // time.tzname: two names always, the same twice in a zone without daylight
  // time.
  if (!os.zone_standard.empty()) {
    const std::string &daylight = os.zone_daylight.empty() ? os.zone_standard : os.zone_daylight;
    system->add(leaf("timezone", values_type{value::from_string(os.zone_standard), value::from_string(daylight)}, "", false));
  }
  // The node exists either way: the XI wizard reads it, so removing it would
  // break discovery rather than hide anything.
  text("agent_version", options.expose_version ? options.agent_version : std::string("hidden"));
  // NCPA reports platform.system(): Linux, Windows, Darwin.
  text("system", str::no_locale::capitalize(os.family));
  text("processor", processor_name(os));
  // NCPA reads the os-release file, which only Linux has; the fact holds the
  // same fields on macOS too.
  if (os.family == "linux" && !os.release.empty()) {
    const auto release = std::make_shared<parent_node>("os_release");
    for (const auto &field : os.release) release->add(leaf(field.first, values_type{value::from_string(field.second)}, ""));
    system->add(release);
  }
  return system;
}

node_ptr build_user(const std::vector<std::string> &users) {
  const auto user = std::make_shared<parent_node>("user");
  user->add(leaf("count", values_type{value::from_int(static_cast<long long>(users.size()))}, "users"));
  values_type names;
  names.reserve(users.size());
  for (const std::string &name : users) names.push_back(value::from_string(name));
  user->add(leaf("list", std::move(names), "users", false));
  // The count with the names in its unit, so a check's text says who is on.
  user->add(leaf("countlist", values_type{value::from_int(static_cast<long long>(users.size()))}, "[" + boost::algorithm::join(users, ",") + "] users"));
  return user;
}

node_ptr build_section(const std::string &name, const tree_sources &src, const bound_check *check, int &status, std::string &error) {
  status = 0;
  error.clear();
  // Run one source's query. False when it did not answer with its list, in
  // which case its part of the node is left out and, when the request's check
  // is bound to it, the check's own message is the answer.
  const auto run = [&](const std::string &source, std::string &message) {
    const int code = src.run(source_query(source, check, std::string(), src.os_platform), message);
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
    const bool judges_swap_io = check != nullptr && check->source == "swap_io";
    for (const std::string source : {"virtual", "swap"}) {
      // A check bound to one of them needs only that one, or to what was
      // swapped, which is on the swap.
      if (check != nullptr && !check->source.empty() && check->source != source && !(judges_swap_io && source == "swap")) continue;
      std::string message;
      // What was swapped is a check of its own, asked when a walk or a check
      // shows it. On Windows NCPA has none of it.
      swap_totals swapped;
      bool have_swapped = false;
      const bool shows_swapped = under(src.path, 1, "swap") && under(src.path, 2, "swapped_in", "swapped_out") && (check == nullptr || src.path.size() == 3);
      if (source == "swap" && src.os_platform != platform::windows && (judges_swap_io || shows_swapped)) {
        run("swap_io", message);
        have_swapped = parse_swap_io(message, swapped);
        if (!have_swapped) failed("swap_io", message);
        message.clear();
      }
      run(source, message);
      node_ptr section;
      if (parse_memory(source, message, section, have_swapped ? &swapped : nullptr)) {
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
  if (name == "disk") {
    // A check on one disk lists them all first, to find the drive behind the
    // NCPA name, then has the check that measures the value judge that one. A
    // disk that is not there is a missing node, answered with the others still
    // listed, for the hint NCPA takes from them.
    std::string message;
    std::vector<disk_io_row> physical;
    const bool physical_bound = check != nullptr && check->source == "disk_io";
    const bool logical_bound = check != nullptr && check->source == "disk";
    if (src.os_platform != platform::windows && !logical_bound && (physical_bound || under(src.path, 1, "physical"))) {
      src.run(source_query("disk_io", nullptr, std::string(), src.os_platform), message);
      const bool listed = parse_disk_io(message, physical);
      if (!listed) failed("disk_io", message);
      if (physical_bound) {
        if (!listed) return std::make_shared<parent_node>("disk");
        const auto it = std::find_if(physical.begin(), physical.end(), [check](const disk_io_row &r) { return disk_name(r.name) == check->subject; });
        std::string id;
        if (it == physical.end() || !quoted(it->name, id)) return build_disk({}, physical);
        message.clear();
        status = src.run(source_query("disk_io", check, "name = " + id, src.os_platform), message);
        std::vector<disk_io_row> one;
        if (parse_disk_io(message, one) && !one.empty()) return build_disk({}, one);
        failed("disk_io", message);
        return build_disk({}, physical);
      }
      message.clear();
    }
    std::vector<disk_row> rows;
    if (!logical_bound && !under(src.path, 1, "logical")) return build_disk(rows, physical);
    src.run(source_query("disk", nullptr, std::string(), src.os_platform), message);
    if (!parse_disks(message, rows, src.os_platform)) {
      failed("disk", message);
      // The disks were listed all the same.
      if (!physical.empty()) return build_disk({}, physical);
      return std::make_shared<parent_node>("disk");
    }
    if (!logical_bound) {
      if (src.volumes) add_volume_facts(rows, src.volumes(), src.os_platform);
      return build_disk(rows, physical);
    }
    std::vector<disk_row> one;
    for (const disk_row &r : rows) {
      if (disk_name(r.drive) == check->subject && !excluded_filesystem(r.filesystem)) one.push_back(r);
    }
    if (one.empty()) return build_disk(rows);
    std::string drive;
    if (!quoted(one.front().drive, drive)) return build_disk({});
    message.clear();
    status = src.run(source_query("disk", check, "drive = " + drive, src.os_platform), message);
    if (!parse_disks(message, rows, src.os_platform) || rows.empty()) {
      failed("disk", message);
      return build_disk(one);
    }
    return build_disk(rows);
  }
  if (name == "interface") {
    // As for a disk: a check on one interface lists them all first, to find
    // the check_network name behind the NCPA name, then has check_network
    // judge that one.
    std::string message;
    std::vector<interface_row> rows;
    const bool bound = check != nullptr && check->source == "interface" && !check->subject.empty();
    src.run(source_query("interface", nullptr, std::string(), src.os_platform), message);
    if (!parse_interfaces(message, rows, src.os_platform)) {
      failed("interface", message);
      if (bound) status = 3;
      return std::make_shared<parent_node>("interface");
    }
    if (!bound) return build_interface(rows);
    std::vector<interface_row> one;
    for (const interface_row &r : rows) {
      if (r.name == check->subject) one.push_back(r);
    }
    if (one.empty()) return build_interface(rows);
    std::string id;
    if (!quoted(one.front().id, id)) return build_interface({});
    message.clear();
    status = src.run(source_query("interface", check, "name = " + id, src.os_platform), message);
    if (!parse_interfaces(message, rows, src.os_platform) || rows.empty()) {
      failed("interface", message);
      status = 3;
      return build_interface(one);
    }
    return build_interface(rows);
  }
  if (name == "services") {
    std::string select, critical;
    if (!service_selection(src.params, select, critical, error, src.os_platform)) {
      // Said as the check's answer.
      if (error.compare(0, 9, "UNKNOWN: ") == 0) error.erase(0, 9);
      status = 3;
      return std::make_shared<parent_node>("services");
    }
    bound_check judged;
    const bool bound = check != nullptr && check->source == "service";
    if (bound) {
      judged = *check;
      judged.critical = critical;
    }
    std::string message;
    const int code = src.run(source_query("service", bound ? &judged : nullptr, select, src.os_platform), message);
    if (bound) status = code;
    service_states services;
    if (parse_services(message, services, src.os_platform)) return build_services(services, src.params, bound ? code : 0);
    failed("service", message);
    return std::make_shared<parent_node>("services");
  }
  if (name == "processes") {
    std::string select;
    if (!process_selection(src.params, select, error, src.units, src.os_platform)) {
      if (error.compare(0, 9, "UNKNOWN: ") == 0) error.erase(0, 9);
      status = 3;
      return std::make_shared<parent_node>("processes");
    }
    const bool bound = check != nullptr && check->source == "process";
    // What process_selection() made a term of: not a cpu_percent=0.
    bool cpu_given = false;
    double least_cpu = 0;
    const bool cpu_filter = !select.empty() && param_number(src.params, "cpu_percent", cpu_given, least_cpu) && cpu_given && least_cpu > 0;
    process_scope scope;
    // The check lists no paths and no command lines, so what a command line
    // holds cannot reach it.
    scope.details = !bound;
    scope.owner = !param_values(src.params, "username").empty() || (bound ? !param_true(src.params, "short_output") : src.process_owner);
    scope.cpu = src.process_cpu || cpu_filter;
    scope.token = src.separator_token;
    std::string message;
    std::vector<process_row> rows;
    std::size_t count = 0;
    int code = src.run(process_query(check, select, scope, src.os_platform), message);
    bool parsed = parse_processes(message, rows, src.os_platform, &count, scope);
    if (!parsed && src.os_platform == platform::windows && scope.cpu && !cpu_filter) {
      // CheckSystem on Windows only knows the CPU use while its collector
      // samples it (`process cpu`), and refuses delta=true otherwise. The
      // rest of the answer does not depend on it. A request that filters on
      // it does, and gets the check's message.
      scope.cpu = false;
      // Its answer stands also when it fails: the refusal comes before
      // check_process looks at the rest, so only this one names what is wrong.
      message.clear();
      code = src.run(process_query(check, select, scope, src.os_platform), message);
      parsed = parse_processes(message, rows, src.os_platform, &count, scope);
    }
    if (bound) status = code;
    if (!scope.owner) {
      for (process_row &r : rows) r.username.clear();
    }
    if (parsed) return build_processes(rows, src.params, src.os_platform, static_cast<long long>(count));
    failed("process", message);
    return std::make_shared<parent_node>("processes");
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

const std::vector<std::string> &root_section_names() {
  static const std::vector<std::string> names = {"cpu", "memory", "disk", "interface", "plugins", "user", "system", "services", "processes"};
  return names;
}

node_ptr build_root(const tree_sources &src) {
  const auto root = std::make_shared<parent_node>("root");
  tree_sources quick = src;
  quick.process_cpu = false;
  if (src.os_platform == platform::windows) quick.process_owner = false;
  // The controller adds plugins.
  for (const std::string &name : root_section_names()) {
    if (name == "plugins") continue;
    int status = 0;
    std::string error;
    root->add(build_section(name, quick, nullptr, status, error));
  }
  return root;
}

}  // namespace ncpa
