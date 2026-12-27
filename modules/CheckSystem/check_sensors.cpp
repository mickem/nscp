// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_sensors.hpp"

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/json.hpp>
#include <cmath>
#include <locale>
#include <nscapi/protobuf/functions_response.hpp>
#include <sstream>
#include <stdexcept>

namespace sensors_check {

boost::optional<sensor_type> map_sensor_type(const std::string &helper_sensor_type) {
  const std::string type = boost::algorithm::to_lower_copy(helper_sensor_type);
  if (type == "fan") return sensor_type::fan;
  if (type == "voltage") return sensor_type::voltage;
  if (type == "clock") return sensor_type::clock;
  return boost::none;
}

sensors_type sensors_from_rows(std::vector<sensor_row> rows, const std::map<std::string, std::string> &hardware, const std::string &source) {
  // WMI hands the instances back in no particular order (and the web server
  // in the order of its tree); sort them so the
  // list, and which of two same-named sensors gets the "-1", is stable.
  std::sort(rows.begin(), rows.end(), [](const sensor_row &a, const sensor_row &b) { return a.identifier < b.identifier; });

  sensors_type out;
  unique_names names;
  for (const sensor_row &row : rows) {
    const boost::optional<sensor_type> type = map_sensor_type(row.sensor_type);
    if (!type || !row.value) continue;
    if (!std::isfinite(row.value.value())) continue;

    sensor s;
    s.type = type.value();
    // The provider publishes a 32-bit float: 1.248 arrives as 1.24800002575.
    // No sensor resolves better than a millivolt, so that is where it is cut.
    s.value = std::round(row.value.value() * 1000.0) / 1000.0;
    s.id = row.identifier;
    s.label = row.name.empty() ? row.identifier : row.name;
    const std::map<std::string, std::string>::const_iterator chip = hardware.find(row.parent);
    s.chip = (chip != hardware.end() && !chip->second.empty()) ? chip->second : row.parent;
    s.name = names.claim(s.chip.empty() ? s.label : s.chip + " " + s.label);
    s.source = source;
    out.push_back(s);
  }
  return out;
}

boost::optional<double> parse_reading(const std::string &text) {
  const std::string t = boost::trim_copy(text);
  std::size_t n = 0;
  while (n < t.size() && ((t[n] >= '0' && t[n] <= '9') || t[n] == '.' || t[n] == ',' || t[n] == '-' || t[n] == '+')) ++n;
  if (n == 0) return boost::none;
  // What follows the number is the unit. More digits after a gap would be a
  // grouped number ("1 200"), and reading its first group would be a wrong
  // value rather than no value. The gap may be a no-break space (C2 A0).
  std::size_t rest = n;
  while (rest < t.size() && (t[rest] == ' ' || t[rest] == '\t' || static_cast<unsigned char>(t[rest]) == 0xC2 || static_cast<unsigned char>(t[rest]) == 0xA0))
    ++rest;
  if (rest < t.size() && t[rest] >= '0' && t[rest] <= '9') return boost::none;

  std::string number = t.substr(0, n);
  for (char &c : number) {
    if (c == ',') c = '.';
  }
  // The classic locale, not the process's: the agent may itself run under a
  // locale whose decimal separator is a comma.
  std::istringstream in(number);
  in.imbue(std::locale::classic());
  double value = 0;
  if (!(in >> value)) return boost::none;
  // "1.234.5" is not a number this can vouch for.
  if (in.peek() != std::istringstream::traits_type::eof()) return boost::none;
  return value;
}

namespace {

std::string text_of(const boost::json::object &node, const char *key) {
  const boost::json::value *v = node.if_contains(key);
  if (v == nullptr || !v->is_string()) return "";
  return boost::trim_copy(std::string(v->as_string().c_str()));
}

// "/lpc/nct6798d/fan/0" is "<hardware>/<type>/<index>".
std::string segment_from_end(const std::string &identifier, const int which) {
  std::string::size_type end = identifier.size();
  for (int i = 0; i < which; ++i) {
    if (end == 0) return "";
    const std::string::size_type slash = identifier.rfind('/', end - 1);
    if (slash == std::string::npos) return "";
    end = slash;
  }
  if (end == 0) return "";
  const std::string::size_type start = identifier.rfind('/', end - 1);
  return start == std::string::npos ? "" : identifier.substr(start + 1, end - start - 1);
}

std::string hardware_of(const std::string &identifier) {
  std::string::size_type end = identifier.rfind('/');
  if (end == std::string::npos || end == 0) return "";
  end = identifier.rfind('/', end - 1);
  return end == std::string::npos ? "" : identifier.substr(0, end);
}

boost::optional<double> reading_of(const boost::json::object &node) {
  // RawValue is the reading without the display formatting, where the
  // helper's version has it; Value is the text its own page shows.
  if (const boost::json::value *raw = node.if_contains("RawValue")) {
    if (raw->is_double()) return raw->as_double();
    if (raw->is_int64()) return static_cast<double>(raw->as_int64());
    if (raw->is_uint64()) return static_cast<double>(raw->as_uint64());
    if (raw->is_string()) {
      const boost::optional<double> parsed = parse_reading(std::string(raw->as_string().c_str()));
      if (parsed) return parsed;
    }
  }
  return parse_reading(text_of(node, "Value"));
}

// The tree is computer > hardware (> sub-hardware) > type group ("Fans") >
// sensor. `ancestors` is the path from the root to the node's parent.
void collect(const boost::json::object &node, std::vector<const boost::json::object *> &ancestors, web_rows &out) {
  const std::string id = text_of(node, "SensorId");
  if (!id.empty()) {
    sensor_row row;
    row.identifier = id;
    row.name = text_of(node, "Text");
    row.sensor_type = text_of(node, "Type");
    // Releases older than the Type field still say it in the identifier.
    if (row.sensor_type.empty()) row.sensor_type = segment_from_end(id, 1);
    row.value = reading_of(node);

    // The hardware is the nearest ancestor that says it is one. Releases
    // that do not mark them have it two levels up, above the type group.
    const boost::json::object *hardware = nullptr;
    for (std::vector<const boost::json::object *>::const_reverse_iterator it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
      if (!text_of(**it, "HardwareId").empty()) {
        hardware = *it;
        break;
      }
    }
    if (hardware != nullptr) {
      row.parent = text_of(*hardware, "HardwareId");
    } else {
      row.parent = hardware_of(id);
      if (ancestors.size() >= 2) hardware = ancestors[ancestors.size() - 2];
    }
    if (hardware != nullptr && !row.parent.empty() && out.hardware.find(row.parent) == out.hardware.end())
      out.hardware[row.parent] = text_of(*hardware, "Text");
    out.rows.push_back(row);
  }

  const boost::json::value *children = node.if_contains("Children");
  if (children == nullptr || !children->is_array()) return;
  ancestors.push_back(&node);
  for (const boost::json::value &child : children->as_array()) {
    if (child.is_object()) collect(child.as_object(), ancestors, out);
  }
  ancestors.pop_back();
}

}  // namespace

web_rows rows_from_data_json(const std::string &body) {
  // A byte order mark is not JSON, but it is what some .NET writers emit.
  const bool bom = body.size() >= 3 && static_cast<unsigned char>(body[0]) == 0xEF && static_cast<unsigned char>(body[1]) == 0xBB &&
                   static_cast<unsigned char>(body[2]) == 0xBF;
  boost::system::error_code ec;
  // The parser's own depth limit (32) bounds the recursion below.
  const boost::json::value root = boost::json::parse(bom ? body.substr(3) : body, ec);
  if (ec) throw std::runtime_error("not JSON: " + ec.message());
  if (!root.is_object()) throw std::runtime_error("not a JSON object");
  web_rows out;
  std::vector<const boost::json::object *> ancestors;
  collect(root.as_object(), ancestors, out);
  return out;
}

void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, const web_config &web) {
  try {
    check_from(request, response, read_sensors(web));
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to read hardware sensors: " + std::string(e.what()));
  }
}

}  // namespace sensors_check
