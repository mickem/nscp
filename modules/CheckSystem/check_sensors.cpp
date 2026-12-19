// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_sensors.hpp"

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <cmath>
#include <nscapi/protobuf/functions_response.hpp>

namespace sensors_check {

boost::optional<sensor_type> map_sensor_type(const std::string &wmi_sensor_type) {
  const std::string type = boost::algorithm::to_lower_copy(wmi_sensor_type);
  if (type == "fan") return sensor_type::fan;
  if (type == "voltage") return sensor_type::voltage;
  if (type == "clock") return sensor_type::clock;
  return boost::none;
}

sensors_type sensors_from_rows(std::vector<wmi_sensor_row> rows, const std::map<std::string, std::string> &hardware, const std::string &source) {
  // WMI hands the instances back in no particular order; sort them so the
  // list, and which of two same-named sensors gets the "-1", is stable.
  std::sort(rows.begin(), rows.end(), [](const wmi_sensor_row &a, const wmi_sensor_row &b) { return a.identifier < b.identifier; });

  sensors_type out;
  unique_names names;
  for (const wmi_sensor_row &row : rows) {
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

void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    check_from(request, response, read_sensors());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to read hardware sensors: " + std::string(e.what()));
  }
}

}  // namespace sensors_check
