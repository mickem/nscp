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
using sensors_check::sensor_row;
using sensors_check::sensor_type;

sensor_row row(const std::string &identifier, const std::string &name, const std::string &type, const std::string &parent, const double value) {
  sensor_row r;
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
  std::vector<sensor_row> rows;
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
  std::vector<sensor_row> rows;
  sensor_row no_value = row("/lpc/x/fan/0", "Fan #1", "Fan", "/lpc/x", 0);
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
  std::vector<sensor_row> rows;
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

// The web reader: LibreHardwareMonitor's data.json. The helper renders the
// readings for display, in the locale of the user who runs it.

TEST(CheckSensorsWeb, ReadingsParseWithEitherDecimalSeparator) {
  EXPECT_DOUBLE_EQ(sensors_check::parse_reading("1180 RPM").value(), 1180.0);
  EXPECT_DOUBLE_EQ(sensors_check::parse_reading("1,248 V").value(), 1.248);
  EXPECT_DOUBLE_EQ(sensors_check::parse_reading("1.248 V").value(), 1.248);
  EXPECT_DOUBLE_EQ(sensors_check::parse_reading("  14001,0 MHz ").value(), 14001.0);
  EXPECT_DOUBLE_EQ(sensors_check::parse_reading("-12,1 V").value(), -12.1);
  EXPECT_DOUBLE_EQ(sensors_check::parse_reading("0").value(), 0.0);
}

TEST(CheckSensorsWeb, TextThatIsNotOneNumberIsNoReading) {
  EXPECT_FALSE(sensors_check::parse_reading(""));
  EXPECT_FALSE(sensors_check::parse_reading("Value"));
  EXPECT_FALSE(sensors_check::parse_reading("- RPM"));
  // A grouped number: reading "1" out of it would be a wrong value.
  EXPECT_FALSE(sensors_check::parse_reading("1 200 RPM"));
  EXPECT_FALSE(
      sensors_check::parse_reading("1\xC2\xA0"
                                   "200 RPM"));
  EXPECT_FALSE(sensors_check::parse_reading("1.234,5 V"));
}

TEST(CheckSensorsWeb, DataJsonBecomesRowsNamedAfterTheirHardware) {
  // The shape of a release that marks neither the hardware nor the raw value:
  // the hardware is two levels above the sensor, the reading is display text.
  const std::string body =
      "{\"id\":0,\"Text\":\"Sensor\",\"Min\":\"Min\",\"Value\":\"Value\",\"Max\":\"Max\",\"ImageURL\":\"\",\"Children\":["
      "{\"id\":1,\"Text\":\"DESKTOP\",\"Min\":\"\",\"Value\":\"\",\"Max\":\"\",\"Children\":["
      "{\"id\":2,\"Text\":\"ASUS TUF GAMING\",\"Min\":\"\",\"Value\":\"\",\"Max\":\"\",\"Children\":["
      "{\"id\":3,\"Text\":\"Nuvoton NCT6798D\",\"Min\":\"\",\"Value\":\"\",\"Max\":\"\",\"Children\":["
      "{\"id\":4,\"Text\":\"Voltages\",\"Children\":["
      "{\"id\":5,\"Text\":\"Vcore\",\"Min\":\"1,2 V\",\"Value\":\"1,248 V\",\"Max\":\"1,3 "
      "V\",\"SensorId\":\"/lpc/nct6798d/voltage/0\",\"Type\":\"Voltage\",\"Children\":[]}]},"
      "{\"id\":6,\"Text\":\"Fans\",\"Children\":["
      "{\"id\":7,\"Text\":\"Fan #1\",\"Value\":\"1180 RPM\",\"SensorId\":\"/lpc/nct6798d/fan/0\",\"Type\":\"Fan\",\"Children\":[]},"
      "{\"id\":8,\"Text\":\"Fan #2\",\"Value\":\"\",\"SensorId\":\"/lpc/nct6798d/fan/1\",\"Type\":\"Fan\",\"Children\":[]}]},"
      "{\"id\":9,\"Text\":\"Temperatures\",\"Children\":["
      "{\"id\":10,\"Text\":\"CPU\",\"Value\":\"54,0 \xC2\xB0"
      "C\",\"SensorId\":\"/lpc/nct6798d/temperature/0\",\"Type\":\"Temperature\",\"Children\":[]}]}"
      "]}]}]}]}";

  const sensors_check::web_rows data = sensors_check::rows_from_data_json(body);
  ASSERT_EQ(data.rows.size(), 4u);
  EXPECT_EQ(data.hardware.at("/lpc/nct6798d"), "Nuvoton NCT6798D");

  const std::map<std::string, sensor> s = by_name(sensors_check::sensors_from_rows(data.rows, data.hardware, "LibreHardwareMonitor"));
  // The temperature is not this check's and the fan without a reading is left out.
  ASSERT_EQ(s.size(), 2u);
  const sensor &fan = s.at("Nuvoton NCT6798D Fan #1");
  EXPECT_EQ(fan.type, sensor_type::fan);
  EXPECT_DOUBLE_EQ(fan.value.value(), 1180.0);
  EXPECT_EQ(fan.id, "/lpc/nct6798d/fan/0");
  EXPECT_EQ(fan.source, "LibreHardwareMonitor");
  EXPECT_DOUBLE_EQ(s.at("Nuvoton NCT6798D Vcore").value.value(), 1.248);
}

TEST(CheckSensorsWeb, MarkedHardwareAndRawValuesWinOverTheDisplayText) {
  // A sensor directly under a node that says it is the hardware, with a raw
  // reading beside a display text that would parse to something else.
  const std::string body =
      "{\"Text\":\"Sensor\",\"Children\":[{\"Text\":\"PC\",\"Children\":["
      "{\"Text\":\"NVIDIA GeForce RTX 5070\",\"HardwareId\":\"/gpu-nvidia/0\",\"Children\":["
      "{\"Text\":\"Clocks\",\"Children\":["
      "{\"Text\":\"GPU Core\",\"Value\":\"0,7 GHz\",\"RawValue\":\"682,5 MHz\",\"SensorId\":\"/gpu-nvidia/0/clock/0\",\"Type\":\"Clock\"},"
      "{\"Text\":\"GPU Memory\",\"Value\":\"junk\",\"RawValue\":14001,\"SensorId\":\"/gpu-nvidia/0/clock/1\",\"Type\":\"Clock\"}]},"
      "{\"Text\":\"GPU Fan 1\",\"Value\":\"900 RPM\",\"SensorId\":\"/gpu-nvidia/0/fan/1\"}"
      "]}]}]}";

  const sensors_check::web_rows data = sensors_check::rows_from_data_json(body);
  const std::map<std::string, sensor> s = by_name(sensors_check::sensors_from_rows(data.rows, data.hardware, "LibreHardwareMonitor"));
  ASSERT_EQ(s.size(), 3u);
  EXPECT_DOUBLE_EQ(s.at("NVIDIA GeForce RTX 5070 GPU Core").value.value(), 682.5);
  EXPECT_DOUBLE_EQ(s.at("NVIDIA GeForce RTX 5070 GPU Memory").value.value(), 14001.0);
  // No Type field: the identifier says what it is.
  EXPECT_EQ(s.at("NVIDIA GeForce RTX 5070 GPU Fan 1").type, sensor_type::fan);
}

TEST(CheckSensorsWeb, ABodyThatIsNotTheDocumentIsRefusedOrEmpty) {
  EXPECT_THROW(sensors_check::rows_from_data_json("<html>not found</html>"), std::runtime_error);
  EXPECT_THROW(sensors_check::rows_from_data_json("[1,2]"), std::runtime_error);
  EXPECT_THROW(sensors_check::rows_from_data_json(""), std::runtime_error);
  // Some other JSON service on the port: read, and it has no sensors.
  EXPECT_TRUE(sensors_check::rows_from_data_json("{\"status\":\"ok\",\"Children\":\"none\"}").rows.empty());
  // A byte order mark in front of the document is tolerated.
  EXPECT_TRUE(sensors_check::rows_from_data_json("\xEF\xBB\xBF{}").rows.empty());
}

TEST(CheckSensorsWin, ANameSharedAcrossTypesSaysWhichTypeItIs) {
  // A processor labels a core's clock and its voltage alike.
  std::vector<sensor_row> rows;
  rows.push_back(row("/intelcpu/0/clock/1", "P-Core #1", "Clock", "/intelcpu/0", 5171.2));
  rows.push_back(row("/intelcpu/0/voltage/1", "P-Core #1", "Voltage", "/intelcpu/0", 1.181));
  rows.push_back(row("/intelcpu/0/clock/0", "Bus Speed", "Clock", "/intelcpu/0", 99.4));
  std::map<std::string, std::string> h;
  h["/intelcpu/0"] = "Intel Core Ultra 7 265KF";

  const std::map<std::string, sensor> s = by_name(sensors_check::sensors_from_rows(rows, h, "LibreHardwareMonitor"));
  ASSERT_EQ(s.size(), 3u);
  EXPECT_DOUBLE_EQ(s.at("Intel Core Ultra 7 265KF P-Core #1 clock").value.value(), 5171.2);
  EXPECT_DOUBLE_EQ(s.at("Intel Core Ultra 7 265KF P-Core #1 voltage").value.value(), 1.181);
  // The label is the helper's, untouched, and a name nothing shares is too.
  EXPECT_EQ(s.at("Intel Core Ultra 7 265KF P-Core #1 clock").label, "P-Core #1");
  EXPECT_EQ(s.count("Intel Core Ultra 7 265KF Bus Speed"), 1u);
}

TEST(CheckSensorsWeb, TheAddressIsTakenApart) {
  const sensors_check::web_target t = sensors_check::parse_web_url("HTTP://127.0.0.1:8085/data.json");
  EXPECT_EQ(t.error, "");
  EXPECT_EQ(t.protocol, "http");
  EXPECT_EQ(t.host, "127.0.0.1");
  EXPECT_EQ(t.port, "8085");
  EXPECT_EQ(t.path, "/data.json");
  EXPECT_EQ(t.display, "http://127.0.0.1:8085/data.json");

  const sensors_check::web_target bare = sensors_check::parse_web_url("http://sensors.example");
  EXPECT_EQ(bare.error, "");
  EXPECT_EQ(bare.port, "80");
  EXPECT_EQ(bare.path, "/");

  const sensors_check::web_target v6 = sensors_check::parse_web_url("http://[::1]:8085/data.json");
  EXPECT_EQ(v6.error, "");
  EXPECT_EQ(v6.host, "::1");
  EXPECT_EQ(v6.display, "http://[::1]:8085/data.json");

  // A query is requested but not shown: it can carry a token.
  const sensors_check::web_target query = sensors_check::parse_web_url("http://127.0.0.1:8085/data.json?key=s3cret#top");
  EXPECT_EQ(query.path, "/data.json?key=s3cret");
  EXPECT_EQ(query.display, "http://127.0.0.1:8085/data.json");
}

TEST(CheckSensorsWeb, AnAddressWithCredentialsIsRefusedAndNeverRepeated) {
  for (const std::string url : {"http://monitor:s3cret@127.0.0.1:8085/data.json", "http://monitor@127.0.0.1/", "https://monitor:s3cret@host/"}) {
    const sensors_check::web_target t = sensors_check::parse_web_url(url);
    EXPECT_NE(t.error.find("'web server user'"), std::string::npos) << url;
    EXPECT_EQ(t.display, "") << url;
    EXPECT_EQ(t.host, "") << url;
    EXPECT_EQ(t.error.find("s3cret"), std::string::npos) << url;
    EXPECT_EQ(t.error.find("monitor"), std::string::npos) << url;
  }
}

TEST(CheckSensorsWeb, WhatIsNotAnHttpAddressIsRefused) {
  EXPECT_EQ(sensors_check::parse_web_url("127.0.0.1:8085/data.json").error, "is not a URL");
  EXPECT_EQ(sensors_check::parse_web_url("http://").error, "is not a URL");
  EXPECT_EQ(sensors_check::parse_web_url("http://host:port/").error, "is not a URL");
  EXPECT_EQ(sensors_check::parse_web_url("http://host:/").error, "is not a URL");
  EXPECT_EQ(sensors_check::parse_web_url("http://[::1/").error, "is not a URL");
  EXPECT_EQ(sensors_check::parse_web_url("https://127.0.0.1:8085/data.json").error, "is not an http:// address");
}
