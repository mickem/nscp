// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <check/sensors/sensor_check.hpp>
#include <map>
#include <string>
#include <vector>

// check_sensors on Windows. Windows has no sensor API of its own for the
// Super I/O chip: the readings come from the WMI provider of a helper the
// operator runs, LibreHardwareMonitor (root\LibreHardwareMonitor) or its
// ancestor OpenHardwareMonitor (root\OpenHardwareMonitor). Both publish the
// same two classes, Hardware and Sensor.
namespace sensors_check {

// One instance of the provider's Sensor class.
struct wmi_sensor_row {
  std::string identifier;         // "/lpc/nct6798d/fan/0"
  std::string name;               // "Fan #1"
  std::string sensor_type;        // "Fan", "Voltage", "Clock", "Temperature", "Load", ...
  std::string parent;             // the Identifier of the Hardware instance it sits on
  boost::optional<double> value;  // RPM, V, MHz; unset when the provider has no reading
};

// The provider's SensorType for the types this check reports; none for the
// rest (temperatures are check_temperature's, loads and powers nobody's yet).
boost::optional<sensor_type> map_sensor_type(const std::string &wmi_sensor_type);

// Pure half of the reader: the provider's rows as sensors, ordered by
// identifier. `hardware` maps a Hardware instance's Identifier to its Name
// ("/lpc/nct6798d" -> "Nuvoton NCT6798D"); `source` is the helper's name.
sensors_type sensors_from_rows(std::vector<wmi_sensor_row> rows, const std::map<std::string, std::string> &hardware, const std::string &source);

// Query the helper's WMI provider (sensors_source_win.cpp).
readout read_sensors();

// Live check.
void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

}  // namespace sensors_check
