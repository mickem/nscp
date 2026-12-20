// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <check/sensors/sensor_check.hpp>
#include <map>
#include <string>
#include <vector>

// Linked into the CheckSystem test binary of each platform, which supplies
// the plugin singleton.

namespace {

using sensors_check::readout;
using sensors_check::sensor;
using sensors_check::sensor_type;

sensor make(const std::string &chip, const std::string &label, const sensor_type type, const double value) {
  sensor s;
  s.chip = chip;
  s.label = label;
  s.name = chip + "_" + label;
  s.id = chip + "/" + label;
  s.type = type;
  s.value = value;
  s.source = "test";
  return s;
}

// A board with two fans (one header unpopulated), two rails and a clock.
readout board() {
  readout r;
  r.sensors.push_back(make("nct6798", "fan1", sensor_type::fan, 1180));
  r.sensors.push_back(make("nct6798", "fan2", sensor_type::fan, 0));
  r.sensors.push_back(make("nct6798", "Vcore", sensor_type::voltage, 1.248));
  r.sensors.push_back(make("nct6798", "+12V", sensor_type::voltage, 12.096));
  r.sensors.push_back(make("amdgpu", "sclk", sensor_type::clock, 300.0));
  return r;
}

struct result {
  PB::Common::ResultCode code;
  std::string message;
  std::map<std::string, double> perf;
  std::map<std::string, std::string> unit;
};

result run(const readout &data, const std::vector<std::string> &args) {
  PB::Commands::QueryRequestMessage::Request request;
  PB::Commands::QueryResponseMessage::Response response;
  request.set_command("check_sensors");
  for (const std::string &a : args) request.add_arguments(a);
  sensors_check::check_from(request, &response, data);
  result out;
  out.code = response.result();
  for (int i = 0; i < response.lines_size(); ++i) {
    out.message += response.lines(i).message();
    for (int j = 0; j < response.lines(i).perf_size(); ++j) {
      const PB::Common::PerformanceData &p = response.lines(i).perf(j);
      out.perf[p.alias()] = p.has_float_value() ? p.float_value().value() : 0.0;
      out.unit[p.alias()] = p.has_float_value() ? p.float_value().unit() : "";
    }
  }
  return out;
}

}  // namespace

TEST(CheckSensors, FormatNumberIsLocaleNeutralAndTrimmed) {
  EXPECT_EQ(sensors_check::format_number(1180.0, 0), "1180");
  EXPECT_EQ(sensors_check::format_number(1.248, 3), "1.248");
  EXPECT_EQ(sensors_check::format_number(12.1, 3), "12.1");
  EXPECT_EQ(sensors_check::format_number(3.0, 3), "3");
  EXPECT_EQ(sensors_check::format_number(-0.0001, 3), "0");
  EXPECT_EQ(sensors_check::format_number(1800.04, 1), "1800");
}

TEST(CheckSensors, UniqueNamesSuffixDuplicates) {
  sensors_check::unique_names names;
  EXPECT_EQ(names.claim("psu_fan1"), "psu_fan1");
  EXPECT_EQ(names.claim("psu_fan1"), "psu_fan1-1");
  EXPECT_EQ(names.claim("psu_fan1"), "psu_fan1-2");
  EXPECT_EQ(names.claim("psu_fan2"), "psu_fan2");
}

TEST(CheckSensors, TypedKeywordsOnlyHaveAValueOnTheirOwnType) {
  const sensor fan = make("c", "fan1", sensor_type::fan, 1180.4);
  EXPECT_EQ(fan.get_rpm().value(), 1180);
  EXPECT_FALSE(fan.get_voltage());
  EXPECT_FALSE(fan.get_clock());
  const sensor rail = make("c", "in0", sensor_type::voltage, 1.248);
  EXPECT_FALSE(rail.get_rpm());
  EXPECT_DOUBLE_EQ(rail.get_voltage().value(), 1.248);
  EXPECT_EQ(rail.get_unit(), "V");
  EXPECT_EQ(rail.get_low_limit_text(), "none");
}

TEST(CheckSensors, HealthyBoardIsOkWithEveryReadingAsPerfdata) {
  const result r = run(board(), {});
  EXPECT_EQ(r.code, PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message, "OK: All 5 sensor(s) seem ok.");
  ASSERT_EQ(r.perf.size(), 5u) << r.message;
  EXPECT_DOUBLE_EQ(r.perf.at("nct6798_fan1"), 1180);
  EXPECT_DOUBLE_EQ(r.perf.at("nct6798_fan2"), 0);
  EXPECT_DOUBLE_EQ(r.perf.at("nct6798_Vcore"), 1.248);
  EXPECT_DOUBLE_EQ(r.perf.at("amdgpu_sclk"), 300);
  EXPECT_EQ(r.unit.at("nct6798_fan1"), "rpm");
  EXPECT_EQ(r.unit.at("nct6798_+12V"), "V");
  EXPECT_EQ(r.unit.at("amdgpu_sclk"), "MHz");
}

// The default: a stopped fan is not a problem (an unpopulated header reads
// 0), a sensor the chip reports as failed is.
TEST(CheckSensors, DefaultThresholdIsTheChipsFaultFlag) {
  readout data = board();
  data.sensors.front().fault = true;
  const result r = run(data, {});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(r.message, "CRITICAL: nct6798_fan1: 1180 RPM");
}

// A sensor without limits is never outside them; one limit is enough to be.
TEST(CheckSensors, LimitStateComparesTheReadingWithTheChipsLimits) {
  sensor s = make("c", "in0", sensor_type::voltage, 5.0);
  EXPECT_EQ(s.get_limit_state(), "ok");
  s.low_limit = 4.75;
  EXPECT_EQ(s.get_limit_state(), "ok");
  s.value = 4.7;
  EXPECT_EQ(s.get_limit_state(), "low");
  s.high_limit = 5.25;
  s.value = 5.3;
  EXPECT_EQ(s.get_limit_state(), "high");
  s.value = 5.25;
  EXPECT_EQ(s.get_limit_state(), "ok");
}

// A failed sensor without a reading: nothing numeric matches it, so a filter
// on the reading has to let the fault through by name, and it is not perfdata.
TEST(CheckSensors, SensorWithoutAReadingHasNoNumberAnywhere) {
  readout data = board();
  sensor dead = make("psu", "fan1", sensor_type::fan, 0);
  dead.value = boost::none;
  dead.fault = true;
  data.sensors.push_back(dead);
  EXPECT_FALSE(dead.get_rpm());
  EXPECT_EQ(dead.get_limit_state(), "unknown");

  const result r = run(data, {});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(r.message, "CRITICAL: psu_fan1: unknown RPM");
  EXPECT_EQ(r.perf.count("psu_fan1"), 0u);
  EXPECT_EQ(r.perf.size(), 5u);

  // Neither `rpm > 0` nor `rpm < 300` is true of it...
  EXPECT_EQ(run(data, {"filter=type = 'fan' and rpm > 0", "critical=rpm < 300 or fault = 1"}).code, PB::Common::ResultCode::OK);
  // ...so the documented recipe keeps faulted sensors in the filter.
  const result kept = run(data, {"filter=type = 'fan' and (rpm > 0 or fault = 1)", "critical=rpm < 300 or fault = 1"});
  EXPECT_EQ(kept.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(kept.message, "CRITICAL: psu_fan1: unknown RPM");
}

TEST(CheckSensors, AlarmIsAvailableButNotADefault) {
  readout data = board();
  data.sensors.back().alarm = true;
  EXPECT_EQ(run(data, {}).code, PB::Common::ResultCode::OK);
  const result r = run(data, {"warning=alarm = 1"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::WARNING);
  EXPECT_EQ(r.message, "WARNING: amdgpu_sclk: 300 MHz");
}

// rpm has no value on a voltage, so `rpm < 500` cannot trip on a 12 V rail.
TEST(CheckSensors, TypedThresholdsIgnoreOtherTypes) {
  const result r = run(board(), {"warning=rpm < 500", "critical=voltage > 13 or voltage < 1"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::WARNING);
  EXPECT_EQ(r.message, "WARNING: nct6798_fan2: 0 RPM");
}

TEST(CheckSensors, VoltageComparesWithItsDecimals) {
  EXPECT_EQ(run(board(), {"filter=label = 'Vcore'", "critical=voltage > 1.2"}).code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(run(board(), {"filter=label = 'Vcore'", "critical=voltage > 1.3"}).code, PB::Common::ResultCode::OK);
}

TEST(CheckSensors, FilterByTypeAndLimits) {
  readout data = board();
  for (sensor &s : data.sensors) {
    if (s.label == "+12V") {
      s.low_limit = 11.4;
      s.high_limit = 12.0;
    }
  }
  const result r = run(data, {"filter=type = 'voltage'", "warning=limit_state != 'ok'",
                              "detail-syntax=${name}=${voltage} (${low_limit}..${high_limit}) ${limit_state}", "top-syntax=${list}"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::WARNING);
  EXPECT_EQ(r.message, "nct6798_Vcore=1.248 (none..none) ok, nct6798_+12V=12.096 (11.4..12) high");
  EXPECT_EQ(r.perf.size(), 2u);
}

TEST(CheckSensors, NoSensorsIsUnknownWithTheReason) {
  readout none;
  none.unavailable = "LibreHardwareMonitor is not running";
  const result r = run(none, {});
  EXPECT_EQ(r.code, PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(r.message, "No hardware sensors found: LibreHardwareMonitor is not running");
  EXPECT_EQ(run(readout(), {}).message, "No hardware sensors found");
}

TEST(CheckSensors, OptionsAreParsedBeforeTheReadout) {
  const result bad = run(readout(), {"no-such-option=1"});
  EXPECT_EQ(bad.code, PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(bad.message.find("no-such-option"), std::string::npos) << bad.message;
  const result help = run(readout(), {"help"});
  EXPECT_NE(help.message.find("critical=fault = 1"), std::string::npos) << help.message;
}

TEST(CheckSensors, FilterMatchingNothingIsUnknown) {
  const result r = run(board(), {"filter=type = 'no-such-type'"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(r.message, "UNKNOWN: No sensors match the filter.");
}
