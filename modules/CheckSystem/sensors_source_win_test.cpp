// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "check_sensors.hpp"

// The pure half of the Windows reader: the rows of the LibreHardwareMonitor /
// OpenHardwareMonitor Sensor class as sensors. The keywords and the check
// itself are covered by include/check/sensors/sensor_check_test.cpp.

namespace {

using sensors_check::sensor;
using sensors_check::sensor_type;
using sensors_check::wmi_sensor_row;

wmi_sensor_row row(const std::string &identifier, const std::string &name, const std::string &type, const std::string &parent, const double value) {
  wmi_sensor_row r;
  r.identifier = identifier;
  r.name = name;
  r.sensor_type = type;
  r.parent = parent;
  r.value = value;
  return r;
}

std::map<std::string, std::string> hardware() {
  std::map<std::string, std::string> h;
  h["/lpc/nct6798d"] = "Nuvoton NCT6798D";
  h["/intelcpu/0"] = "Intel Core i7-9700K";
  return h;
}

std::map<std::string, sensor> by_name(const sensors_check::sensors_type &list) {
  std::map<std::string, sensor> out;
  for (const sensor &s : list) out[s.name] = s;
  return out;
}

}  // namespace

TEST(CheckSensorsWin, MapsTheTypesTheCheckReports) {
  EXPECT_EQ(sensors_check::map_sensor_type("Fan").value(), sensor_type::fan);
  EXPECT_EQ(sensors_check::map_sensor_type("Voltage").value(), sensor_type::voltage);
  EXPECT_EQ(sensors_check::map_sensor_type("clock").value(), sensor_type::clock);
  EXPECT_FALSE(sensors_check::map_sensor_type("Temperature"));
  EXPECT_FALSE(sensors_check::map_sensor_type("Control"));
  EXPECT_FALSE(sensors_check::map_sensor_type(""));
}

TEST(CheckSensorsWin, RowsBecomeSensorsNamedAfterTheirHardware) {
  std::vector<wmi_sensor_row> rows;
  rows.push_back(row("/lpc/nct6798d/fan/0", "Fan #1", "Fan", "/lpc/nct6798d", 1180.0));
  rows.push_back(row("/lpc/nct6798d/voltage/0", "Vcore", "Voltage", "/lpc/nct6798d", 1.2480000257));
  rows.push_back(row("/intelcpu/0/clock/1", "CPU Core #1", "Clock", "/intelcpu/0", 4700.0347));
  rows.push_back(row("/intelcpu/0/temperature/0", "CPU Package", "Temperature", "/intelcpu/0", 54.0));
  rows.push_back(row("/intelcpu/0/load/0", "CPU Total", "Load", "/intelcpu/0", 3.5));

  const std::map<std::string, sensor> s = by_name(sensors_check::sensors_from_rows(rows, hardware(), "LibreHardwareMonitor"));
  ASSERT_EQ(s.size(), 3u);

  const sensor &fan = s.at("Nuvoton NCT6798D Fan #1");
  EXPECT_EQ(fan.type, sensor_type::fan);
  EXPECT_DOUBLE_EQ(fan.value.value(), 1180.0);
  EXPECT_EQ(fan.chip, "Nuvoton NCT6798D");
  EXPECT_EQ(fan.label, "Fan #1");
  EXPECT_EQ(fan.id, "/lpc/nct6798d/fan/0");
  EXPECT_EQ(fan.source, "LibreHardwareMonitor");
  // The provider has no limits and no alarm flags to offer.
  EXPECT_FALSE(fan.low_limit);
  EXPECT_FALSE(fan.high_limit);
  EXPECT_FALSE(fan.alarm);
  EXPECT_FALSE(fan.fault);

  // A 32-bit float's noise is cut at the millivolt.
  EXPECT_DOUBLE_EQ(s.at("Nuvoton NCT6798D Vcore").value.value(), 1.248);
  EXPECT_DOUBLE_EQ(s.at("Intel Core i7-9700K CPU Core #1").value.value(), 4700.035);
}

TEST(CheckSensorsWin, RowsWithoutAReadingAreLeftOut) {
  std::vector<wmi_sensor_row> rows;
  wmi_sensor_row no_value = row("/lpc/x/fan/0", "Fan #1", "Fan", "/lpc/x", 0);
  no_value.value = boost::none;
  rows.push_back(no_value);
  rows.push_back(row("/lpc/x/fan/1", "Fan #2", "Fan", "/lpc/x", 0.0));

  const sensors_check::sensors_type s = sensors_check::sensors_from_rows(rows, hardware(), "OpenHardwareMonitor");
  ASSERT_EQ(s.size(), 1u);
  // An unknown parent names the sensor after the parent's identifier, and a
  // stopped fan is a reading like any other.
  EXPECT_EQ(s.front().name, "/lpc/x Fan #2");
  EXPECT_DOUBLE_EQ(s.front().value.value(), 0.0);
}

TEST(CheckSensorsWin, SameNamedSensorsStayDistinctInIdentifierOrder) {
  std::vector<wmi_sensor_row> rows;
  rows.push_back(row("/gpu/1/fan/0", "GPU Fan", "Fan", "/gpu/1", 900.0));
  rows.push_back(row("/gpu/0/fan/0", "GPU Fan", "Fan", "/gpu/0", 800.0));
  std::map<std::string, std::string> h;
  h["/gpu/0"] = "NVIDIA GeForce RTX 3080";
  h["/gpu/1"] = "NVIDIA GeForce RTX 3080";

  const std::map<std::string, sensor> s = by_name(sensors_check::sensors_from_rows(rows, h, "LibreHardwareMonitor"));
  ASSERT_EQ(s.size(), 2u);
  EXPECT_DOUBLE_EQ(s.at("NVIDIA GeForce RTX 3080 GPU Fan").value.value(), 800.0);
  EXPECT_DOUBLE_EQ(s.at("NVIDIA GeForce RTX 3080 GPU Fan-1").value.value(), 900.0);
}
