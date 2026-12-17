// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <check/sensors/sensor_check.hpp>
#include <cmath>
#include <locale>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <sstream>

namespace sensors_check {

std::string type_name(const sensor_type type) {
  switch (type) {
    case sensor_type::fan:
      return "fan";
    case sensor_type::voltage:
      return "voltage";
    case sensor_type::clock:
      return "clock";
  }
  return "unknown";
}

std::string type_unit(const sensor_type type) {
  switch (type) {
    case sensor_type::fan:
      return "RPM";
    case sensor_type::voltage:
      return "V";
    case sensor_type::clock:
      return "MHz";
  }
  return "";
}

std::string format_number(const double value, const int decimals) {
  if (!std::isfinite(value)) return "0";
  std::ostringstream ss;
  ss.imbue(std::locale::classic());
  ss.setf(std::ios::fixed);
  ss.precision(decimals < 0 ? 0 : decimals);
  ss << value;
  std::string out = ss.str();
  if (out.find('.') != std::string::npos) {
    out.erase(out.find_last_not_of('0') + 1);
    if (!out.empty() && out[out.size() - 1] == '.') out.erase(out.size() - 1);
  }
  if (out == "-0") out = "0";
  return out;
}

namespace {
int decimals_for(const sensor_type type) {
  switch (type) {
    case sensor_type::fan:
      return 0;
    case sensor_type::voltage:
      return 3;
    case sensor_type::clock:
      return 1;
  }
  return 3;
}
}  // namespace

std::string sensor::get_value_text() const { return value ? format_number(value.value(), decimals_for(type)) : "unknown"; }

boost::optional<long long> sensor::get_rpm() const {
  if (type != sensor_type::fan || !value) return boost::none;
  return static_cast<long long>(std::llround(value.value()));
}
boost::optional<double> sensor::get_voltage() const {
  if (type != sensor_type::voltage) return boost::none;
  return value;
}
boost::optional<double> sensor::get_clock() const {
  if (type != sensor_type::clock) return boost::none;
  return value;
}
std::string sensor::get_low_limit_text() const { return low_limit ? format_number(low_limit.value(), decimals_for(type)) : "none"; }
std::string sensor::get_high_limit_text() const { return high_limit ? format_number(high_limit.value(), decimals_for(type)) : "none"; }

std::string sensor::get_limit_state() const {
  if (!value) return "unknown";
  if (low_limit && value.value() < low_limit.value()) return "low";
  if (high_limit && value.value() > high_limit.value()) return "high";
  return "ok";
}

std::string unique_names::claim(const std::string &name) {
  std::string unique = name;
  for (int n = 1; !seen_.insert(unique).second; ++n) unique = name + "-" + std::to_string(n);
  return unique;
}

filter_obj_handler::filter_obj_handler() {
  typedef std::shared_ptr<sensor> obj;
  registry_.add_string_var("name", &sensor::get_name, "The sensor's name: the chip and the sensor's label on it, unique on the host")
      .add_string_var("id", &sensor::get_id, "The identifier the data source gives the sensor, e.g. hwmon2/fan1 or /lpc/nct6798d/fan/0")
      .add_string_var("chip", &sensor::get_chip, "The chip or device the sensor sits on, e.g. nct6798 or Nuvoton NCT6798D")
      .add_string_var("label", &sensor::get_label, "The sensor's label on its chip, e.g. fan1, Vcore or CPU Core #1")
      .add_string_var("type", &sensor::get_type, "What the sensor measures: fan, voltage or clock")
      .add_string_var("unit", &sensor::get_unit, "The unit of the reading: RPM for a fan, V for a voltage, MHz for a clock")
      .add_string_var("limit_state", &sensor::get_limit_state,
                      "The reading against the chip's limits: low (below low_limit), high (above high_limit), ok (within them, or the chip has none) or "
                      "unknown (no reading)")
      .add_string_var("source", &sensor::get_source, "Where the reading comes from: hwmon, LibreHardwareMonitor or OpenHardwareMonitor");

  registry_
      .add_optional_float_var(
          "value", [](obj o) { return o->get_value(); }, [](obj o) { return o->get_value_text(); },
          "The reading, in the sensor's own unit (see unit); unknown when the chip has none to give. Compare it together with type, or use rpm, voltage or "
          "clock")
      .no_perf()
      .add_optional_int_var(
          "rpm", [](obj o) { return o->get_rpm(); }, "none",
          "Fan speed in revolutions per minute; has no value on a sensor that is not a fan, or has no reading")
      .add_int_perf("rpm")
      .add_optional_float_var(
          "voltage", [](obj o) { return o->get_voltage(); }, [](obj o) { return o->get_value_text(); }, "none",
          "Voltage in volts; has no value on a sensor that is not a voltage, or has no reading")
      .add_float_perf("V")
      .add_optional_float_var(
          "clock", [](obj o) { return o->get_clock(); }, [](obj o) { return o->get_value_text(); }, "none",
          "Clock frequency in MHz; has no value on a sensor that is not a clock, or has no reading")
      .add_float_perf("MHz")
      .add_optional_float_var(
          "low_limit", [](obj o) { return o->get_low_limit(); }, [](obj o) { return o->get_low_limit_text(); }, "none",
          "The lower limit configured in the chip, in the sensor's unit (the warning limit, or the critical one when that is all the chip has); has no value "
          "when "
          "the chip has none (always on Windows)")
      .no_perf()
      .add_optional_float_var(
          "high_limit", [](obj o) { return o->get_high_limit(); }, [](obj o) { return o->get_high_limit_text(); }, "none",
          "The upper limit configured in the chip, in the sensor's unit (the warning limit, or the critical one when that is all the chip has); has no value "
          "when "
          "the chip has none (always on Windows)")
      .no_perf();

  registry_
      .add_int_var("alarm", parsers::where::type_bool, &sensor::get_alarm,
                   "1 when the chip itself flags the reading as outside its configured limits (always 0 on Windows)")
      .no_perf()
      .add_int_var("fault", parsers::where::type_bool, &sensor::get_fault, "1 when the chip reports the sensor as failed or disconnected (always 0 on Windows)")
      .no_perf();
}

void check_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, const readout &data) {
  modern_filter::data_container mdata;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, mdata);

  filter_type filter;
  // No reading is wrong on every board: an unpopulated fan header reads 0 RPM,
  // and a chip nobody configured raises its alarms on perfectly good rails.
  // The one thing that is a problem wherever it shows up is the chip saying
  // the sensor itself has failed.
  filter_helper.add_options("", "fault = 1", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${problem_list}", "${name}: ${value} ${unit}", "${name}", "%(status): No sensors match the filter.",
                           "%(status): All %(count) sensor(s) seem ok.");
  // The readings are the point of the check, so they are perfdata whether or
  // not a threshold names them.
  filter_helper.set_default_perf_config("extra(rpm;voltage;clock)");

  if (!filter_helper.parse_options()) return;

  if (!filter_helper.build_filter(filter)) return;

  if (data.sensors.empty()) {
    std::string message = "No hardware sensors found";
    if (!data.unavailable.empty()) message += ": " + data.unavailable;
    return nscapi::protobuf::functions::set_response_bad(*response, message);
  }

  for (const sensor &s : data.sensors) {
    const std::shared_ptr<sensor> record(new sensor(s));
    filter.match(record);
  }
  filter_helper.post_process(filter);
}

}  // namespace sensors_check
