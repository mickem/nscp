// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <check/sensors/sensor_check.hpp>
#include <map>
#include <string>
#include <vector>

// check_sensors on Windows. Windows has no sensor API of its own for the
// Super I/O chip: the readings come from a helper the operator runs,
// LibreHardwareMonitor or its ancestor OpenHardwareMonitor. Both used to
// publish them through a WMI provider (root\LibreHardwareMonitor,
// root\OpenHardwareMonitor: the classes Hardware and Sensor). Current
// LibreHardwareMonitor releases have no WMI provider left, only a web server
// the operator switches on, which serves the same sensors as a JSON tree.
namespace sensors_check {

// One sensor as a helper publishes it: an instance of the WMI Sensor class,
// or a sensor node of the web server's data.json.
struct sensor_row {
  std::string identifier;         // "/lpc/nct6798d/fan/0"
  std::string name;               // "Fan #1"
  std::string sensor_type;        // "Fan", "Voltage", "Clock", "Temperature", "Load", ...
  std::string parent;             // the Identifier of the hardware it sits on
  boost::optional<double> value;  // RPM, V, MHz; unset when the helper has no reading
};

// The helper's sensor type for the types this check reports; none for the
// rest (temperatures are check_temperature's, loads and powers nobody's yet).
boost::optional<sensor_type> map_sensor_type(const std::string &helper_sensor_type);

// Pure half of the readers: the helper's rows as sensors, ordered by
// identifier. `hardware` maps a hardware identifier to its name
// ("/lpc/nct6798d" -> "Nuvoton NCT6798D"); `source` is the helper's name.
sensors_type sensors_from_rows(std::vector<sensor_row> rows, const std::map<std::string, std::string> &hardware, const std::string &source);

// Where LibreHardwareMonitor's web server is
// ([/settings/system/windows/sensors]). An empty url means it is not asked.
struct web_config {
  std::string url;  // "http://127.0.0.1:8085/data.json"
  std::string user;
  std::string password;
};

// The number at the start of a reading as the web server renders it for
// display: "1180 RPM", "1,248 V" (the helper formats with the locale of the
// user running it, so the decimal separator is either). None for a text that
// does not start with one number.
boost::optional<double> parse_reading(const std::string &text);

// What a data.json holds.
struct web_rows {
  std::vector<sensor_row> rows;
  std::map<std::string, std::string> hardware;
};

// Pure half of the web reader: the sensor nodes of a data.json document, with
// the hardware each one sits on. Throws std::runtime_error for a body that is
// not a JSON object.
web_rows rows_from_data_json(const std::string &body);

// Ask the helpers: LibreHardwareMonitor's WMI provider, then its web server,
// then OpenHardwareMonitor's WMI provider (sensors_source_win.cpp).
readout read_sensors(const web_config &web);

// Live check.
void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, const web_config &web);

}  // namespace sensors_check
