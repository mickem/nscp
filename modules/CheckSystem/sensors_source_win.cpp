// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The hardware sensors on Windows: the WMI provider of LibreHardwareMonitor
// or OpenHardwareMonitor. The provider is decoupled - its namespace outlives
// the helper, its instances do not - so an existing namespace with no Sensor
// instance means the helper is installed but not running.

#include <boost/algorithm/string/trim.hpp>
#include <win/com_helpers.hpp>
#include <win/wmi/wmi_query.hpp>

#include "check_sensors.hpp"

namespace sensors_check {

namespace {

struct provider {
  const char *name;
  const char *wmi_namespace;
};

// LibreHardwareMonitor first: it is the maintained one, and a machine that
// has both is running it for the hardware the older helper does not know.
const provider providers[] = {
    {"LibreHardwareMonitor", "root\\LibreHardwareMonitor"},
    {"OpenHardwareMonitor", "root\\OpenHardwareMonitor"},
};

std::string get_s(const wmi_impl::row &r, const char *col) { return boost::trim_copy(r.get_string_or_empty(col)); }

// What one provider answered: `error` is empty when the queries ran.
struct provider_answer {
  std::vector<wmi_sensor_row> rows;
  std::map<std::string, std::string> hardware;
  bool missing;  // the namespace is not there: the helper was never installed
  std::string error;

  provider_answer() : missing(false) {}
};

provider_answer ask(const provider &p) {
  provider_answer out;
  try {
    {
      wmi_impl::query q("select Identifier, Name, SensorType, Value, Parent from Sensor", p.wmi_namespace, "", "");
      wmi_impl::row_enumerator rows = q.execute();
      while (rows.has_next()) {
        const wmi_impl::row &r = rows.get_next();
        wmi_sensor_row row;
        row.identifier = get_s(r, "Identifier");
        row.name = get_s(r, "Name");
        row.sensor_type = get_s(r, "SensorType");
        row.parent = get_s(r, "Parent");
        try {
          row.value = r.get_float_opt("Value");
        } catch (const wmi_impl::wmi_exception &) {
          // A reading that is not a number is no reading; the row is dropped.
        }
        out.rows.push_back(row);
      }
    }
    // The chip names are decoration: without them a sensor is named after
    // its parent's identifier, so a failure here does not fail the read.
    try {
      wmi_impl::query q("select Identifier, Name from Hardware", p.wmi_namespace, "", "");
      wmi_impl::row_enumerator rows = q.execute();
      while (rows.has_next()) {
        const wmi_impl::row &r = rows.get_next();
        out.hardware[get_s(r, "Identifier")] = get_s(r, "Name");
      }
    } catch (const wmi_impl::wmi_exception &) {
    }
  } catch (const wmi_impl::wmi_exception &e) {
    out.missing = e.get_code() == WBEM_E_INVALID_NAMESPACE;
    out.error = e.reason();
  }
  return out;
}

}  // namespace

readout read_sensors() {
  readout out;
  // Scoped COM init (tolerates an apartment already initialised elsewhere).
  const com_helper::mta_scope com;

  std::string why;
  for (const provider &p : providers) {
    const provider_answer answer = ask(p);
    std::string reason;
    if (answer.missing) {
      reason = "is not installed";
    } else if (!answer.error.empty()) {
      reason = "could not be queried (" + answer.error + ")";
    } else if (answer.rows.empty()) {
      reason = "is not running";
    } else {
      out.sensors = sensors_from_rows(answer.rows, answer.hardware, p.name);
      if (!out.sensors.empty()) return out;
      reason = "publishes no fan, voltage or clock sensor";
    }
    if (!why.empty()) why += ", ";
    why += std::string(p.name) + " " + reason;
  }
  out.unavailable = why + " (the sensors are read through the WMI provider of one of them)";
  return out;
}

}  // namespace sensors_check
