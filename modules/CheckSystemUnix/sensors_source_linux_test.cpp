// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <map>
#include <string>

#include "check_sensors.h"

namespace fs = boost::filesystem;

namespace {

using sensors_check::readout;
using sensors_check::sensor;
using sensors_check::sensor_type;

// Builds a fake /sys/class/hwmon in a temp directory.
class SensorsHwmonTest : public ::testing::Test {
 protected:
  fs::path hwmon;

  void SetUp() override {
    hwmon = fs::temp_directory_path() / fs::unique_path("nscp_sensors_test_%%%%-%%%%");
    fs::create_directories(hwmon);
  }
  void TearDown() override {
    boost::system::error_code ec;
    fs::remove_all(hwmon, ec);
  }

  void put(const std::string &dev, const std::string &attr, const std::string &content) {
    fs::create_directories(hwmon / dev);
    std::ofstream ofs((hwmon / dev / attr).string().c_str());
    ofs << content << "\n";
  }

  std::map<std::string, sensor> read() {
    std::map<std::string, sensor> out;
    for (const sensor &s : sensors_check::read_sensors_from(hwmon.string()).sensors) out[s.name] = s;
    return out;
  }
};

}  // namespace

TEST_F(SensorsHwmonTest, ReadsFansVoltagesAndFrequenciesInTheirUnits) {
  put("hwmon0", "name", "nct6798");
  put("hwmon0", "fan1_input", "1180");
  put("hwmon0", "in0_input", "1248");
  put("hwmon0", "in0_label", "Vcore");
  put("hwmon1", "name", "amdgpu");
  put("hwmon1", "freq1_input", "300000000");
  put("hwmon1", "freq1_label", "sclk");

  const std::map<std::string, sensor> s = read();
  ASSERT_EQ(s.size(), 3u);
  const sensor &fan = s.at("nct6798_fan1");
  EXPECT_EQ(fan.type, sensor_type::fan);
  EXPECT_DOUBLE_EQ(fan.value.value(), 1180.0);
  EXPECT_EQ(fan.chip, "nct6798");
  EXPECT_EQ(fan.label, "fan1");
  EXPECT_EQ(fan.id, "hwmon0/fan1");
  EXPECT_EQ(fan.source, "hwmon");
  EXPECT_FALSE(fan.low_limit);
  EXPECT_FALSE(fan.alarm);
  EXPECT_FALSE(fan.fault);

  const sensor &rail = s.at("nct6798_Vcore");
  EXPECT_EQ(rail.type, sensor_type::voltage);
  EXPECT_DOUBLE_EQ(rail.value.value(), 1.248);
  EXPECT_EQ(rail.id, "hwmon0/in0");

  const sensor &clock = s.at("amdgpu_sclk");
  EXPECT_EQ(clock.type, sensor_type::clock);
  EXPECT_DOUBLE_EQ(clock.value.value(), 300.0);
}

// A millivolt reading is the same double a threshold written in volts parses
// to, so a rail sitting exactly on its threshold compares equal.
TEST_F(SensorsHwmonTest, VoltsAreTheNearestDoubleToTheDecimal) {
  put("hwmon0", "name", "chip");
  put("hwmon0", "in0_input", "1248");
  put("hwmon0", "in1_input", "5031");
  put("hwmon0", "in2_input", "3392");
  const std::map<std::string, sensor> s = read();
  EXPECT_EQ(s.at("chip_in0").value.value(), 1.248);
  EXPECT_EQ(s.at("chip_in1").value.value(), 5.031);
  EXPECT_EQ(s.at("chip_in2").value.value(), 3.392);
}

TEST_F(SensorsHwmonTest, LimitsAndAlarmFlags) {
  put("hwmon0", "name", "it8728");
  put("hwmon0", "in1_input", "11400");
  put("hwmon0", "in1_min", "11600");
  put("hwmon0", "in1_max", "12600");
  put("hwmon0", "in1_min_alarm", "1");
  put("hwmon0", "in2_input", "3300");
  put("hwmon0", "in2_alarm", "0");
  put("hwmon0", "fan1_input", "900");
  put("hwmon0", "fan1_min", "600");
  put("hwmon0", "fan1_alarm", "1");

  const std::map<std::string, sensor> s = read();
  const sensor &low = s.at("it8728_in1");
  EXPECT_DOUBLE_EQ(low.low_limit.value(), 11.6);
  EXPECT_DOUBLE_EQ(low.high_limit.value(), 12.6);
  EXPECT_TRUE(low.alarm);
  EXPECT_FALSE(s.at("it8728_in2").alarm);
  EXPECT_FALSE(s.at("it8728_in2").high_limit);
  EXPECT_DOUBLE_EQ(s.at("it8728_fan1").low_limit.value(), 600.0);
  EXPECT_TRUE(s.at("it8728_fan1").alarm);
}

// A channel whose input cannot be read is dropped - unless the chip flags the
// sensor as failed, which is the one thing the default threshold looks for.
TEST_F(SensorsHwmonTest, UnreadableChannelIsKeptOnlyWhenFaulted) {
  put("hwmon0", "name", "psu");
  put("hwmon0", "fan1_input", "");
  put("hwmon0", "fan2_input", "");
  put("hwmon0", "fan2_fault", "1");
  put("hwmon0", "fan3_input", "garbage");

  const std::map<std::string, sensor> s = read();
  ASSERT_EQ(s.size(), 1u);
  EXPECT_TRUE(s.at("psu_fan2").fault);
  // No reading, not a reading of 0.
  EXPECT_FALSE(s.at("psu_fan2").value);
  EXPECT_FALSE(s.at("psu_fan2").get_rpm());
}

// A faulted channel the driver still answers for keeps its reading.
TEST_F(SensorsHwmonTest, FaultedChannelKeepsAReadableValue) {
  put("hwmon0", "name", "psu");
  put("hwmon0", "fan1_input", "0");
  put("hwmon0", "fan1_fault", "1");
  const std::map<std::string, sensor> s = read();
  EXPECT_TRUE(s.at("psu_fan1").fault);
  EXPECT_DOUBLE_EQ(s.at("psu_fan1").value.value(), 0.0);
}

// Chips with only critical limits (PMBus, PSU drivers): limit_state has to
// agree with the _lcrit_alarm / _crit_alarm the alarm keyword counts.
TEST_F(SensorsHwmonTest, CriticalLimitsStandInWhenThereAreNoWarningLimits) {
  put("hwmon0", "name", "pmbus");
  put("hwmon0", "in1_input", "10500");
  put("hwmon0", "in1_lcrit", "10800");
  put("hwmon0", "in1_crit", "13200");
  put("hwmon0", "in1_lcrit_alarm", "1");
  // Both kinds: the warning limits are the tighter pair and win.
  put("hwmon0", "in2_input", "5000");
  put("hwmon0", "in2_min", "4750");
  put("hwmon0", "in2_lcrit", "4500");
  put("hwmon0", "in2_max", "5250");
  put("hwmon0", "in2_crit", "5500");

  const std::map<std::string, sensor> s = read();
  const sensor &crit_only = s.at("pmbus_in1");
  EXPECT_DOUBLE_EQ(crit_only.low_limit.value(), 10.8);
  EXPECT_DOUBLE_EQ(crit_only.high_limit.value(), 13.2);
  EXPECT_TRUE(crit_only.alarm);
  EXPECT_EQ(crit_only.get_limit_state(), "low");
  EXPECT_DOUBLE_EQ(s.at("pmbus_in2").low_limit.value(), 4.75);
  EXPECT_DOUBLE_EQ(s.at("pmbus_in2").high_limit.value(), 5.25);
}

TEST_F(SensorsHwmonTest, DuplicateChipsAndLabelsStayDistinct) {
  put("hwmon0", "name", "corsairpsu");
  put("hwmon0", "fan1_input", "700");
  put("hwmon1", "name", "corsairpsu");
  put("hwmon1", "fan1_input", "800");
  put("hwmon2", "name", "board");
  put("hwmon2", "fan1_input", "1");
  put("hwmon2", "fan1_label", "case fan");
  put("hwmon2", "fan2_input", "2");
  put("hwmon2", "fan2_label", "case fan");

  const std::map<std::string, sensor> s = read();
  ASSERT_EQ(s.size(), 4u);
  EXPECT_DOUBLE_EQ(s.at("corsairpsu_fan1").value.value(), 700.0);
  EXPECT_DOUBLE_EQ(s.at("corsairpsu-1_fan1").value.value(), 800.0);
  EXPECT_DOUBLE_EQ(s.at("board_case_fan").value.value(), 1.0);
  EXPECT_DOUBLE_EQ(s.at("board_case_fan-1").value.value(), 2.0);
}

TEST_F(SensorsHwmonTest, OtherAttributesAreNotChannels) {
  put("hwmon0", "name", "coretemp");
  put("hwmon0", "temp1_input", "45000");
  put("hwmon0", "intrusion0_alarm", "0");
  put("hwmon0", "in_input", "5");
  put("hwmon0", "fanx_input", "5");
  put("hwmon0", "fan1_input_raw", "5");

  const readout r = sensors_check::read_sensors_from(hwmon.string());
  EXPECT_TRUE(r.sensors.empty());
  EXPECT_NE(r.unavailable.find("no hwmon device exposes"), std::string::npos) << r.unavailable;
}

TEST_F(SensorsHwmonTest, ChannelsAreOrderedByNumberNotByName) {
  put("hwmon0", "name", "chip");
  put("hwmon0", "fan10_input", "10");
  put("hwmon0", "fan2_input", "2");
  put("hwmon0", "in0_input", "1000");

  const readout r = sensors_check::read_sensors_from(hwmon.string());
  ASSERT_EQ(r.sensors.size(), 3u);
  sensors_check::sensors_type::const_iterator it = r.sensors.begin();
  EXPECT_EQ((it++)->name, "chip_fan2");
  EXPECT_EQ((it++)->name, "chip_fan10");
  EXPECT_EQ((it++)->name, "chip_in0");
}

TEST_F(SensorsHwmonTest, NoHwmonSaysWhy) {
  const readout empty = sensors_check::read_sensors_from(hwmon.string());
  EXPECT_TRUE(empty.sensors.empty());
  EXPECT_NE(empty.unavailable.find("no hwmon device is registered"), std::string::npos) << empty.unavailable;

  const readout missing = sensors_check::read_sensors_from((hwmon / "nope").string());
  EXPECT_NE(missing.unavailable.find("does not exist"), std::string::npos) << missing.unavailable;
}
