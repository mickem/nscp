// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_pressure.h"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

pressure::resource parsed(const std::string &name, const std::string &content) {
  pressure::resource r;
  r.name = name;
  EXPECT_TRUE(pressure::parse_psi(content, r));
  return r;
}

// A host starved of memory. The cpu file is from a kernel before 5.13.
std::vector<pressure::resource> starved() {
  return {parsed("cpu", "some avg10=12.50 avg60=8.00 avg300=3.25 total=987654321\n"),
          parsed("memory", "some avg10=61.20 avg60=40.75 avg300=12.01 total=5\nfull avg10=35.90 avg60=22.40 avg300=7.77 total=4\n"),
          parsed("io", "some avg10=1.53 avg60=0.87 avg300=0.25 total=3\nfull avg10=0.71 avg60=0.40 avg300=0.11 total=2\n")};
}

struct result {
  PB::Common::ResultCode code;
  std::string message;
  std::map<std::string, double> perf;
  std::map<std::string, std::string> unit;
};

result run(const std::vector<std::string> &args, const std::vector<pressure::resource> &resources) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_pressure");
  for (const std::string &a : args) request.add_arguments(a);
  PB::Commands::QueryResponseMessage::Response response;
  pressure_check::check_from(request, &response, resources, "no data here");
  result out;
  out.code = response.result();
  for (const auto &line : response.lines()) {
    out.message += line.message();
    for (const auto &p : line.perf()) {
      out.perf[p.alias()] = p.float_value().value();
      out.unit[p.alias()] = p.float_value().unit();
    }
  }
  return out;
}

}  // namespace

TEST(CheckPressure, ListsEveryResourceAndHasNoDefaultThresholds) {
  const result r = run({}, starved());
  EXPECT_EQ(PB::Common::ResultCode::OK, r.code);
  EXPECT_EQ("OK: cpu 8.00% some, unknown% full, memory 40.75% some, 22.40% full, io 0.87% some, 0.40% full", r.message);
}

TEST(CheckPressure, EmitsEveryAverageAsPercentPerfdata) {
  const result r = run({}, starved());
  // Three for the cpu, whose `full` line is missing, and six each for the rest.
  EXPECT_EQ(15u, r.perf.size());
  EXPECT_DOUBLE_EQ(12.50, r.perf.at("cpu_some_avg10"));
  EXPECT_DOUBLE_EQ(22.40, r.perf.at("memory_full_avg60"));
  EXPECT_DOUBLE_EQ(0.11, r.perf.at("io_full_avg300"));
  EXPECT_EQ("%", r.unit.at("io_full_avg300"));
  EXPECT_EQ(0u, r.perf.count("cpu_full_avg10"));
}

TEST(CheckPressure, ThresholdsKeepTheDecimals) {
  EXPECT_EQ(PB::Common::ResultCode::WARNING, run({"filter=resource = 'io'", "warning=some_avg60 > 0.8"}, starved()).code);
  EXPECT_EQ(PB::Common::ResultCode::OK, run({"filter=resource = 'io'", "warning=some_avg60 > 0.9"}, starved()).code);
}

TEST(CheckPressure, AThresholdCanNameTheResource) {
  const std::string critical = "critical=resource = 'memory' and full_avg10 > 20";
  const result r = run({critical}, starved());
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code);
  std::vector<pressure::resource> calm = starved();
  calm[1].full.avg10 = 1;
  EXPECT_EQ(PB::Common::ResultCode::OK, run({critical}, calm).code);
}

// A `full` line the kernel does not report is not a 0 a threshold can match.
TEST(CheckPressure, AMissingFullLineMatchesNoNumber) {
  EXPECT_EQ(PB::Common::ResultCode::OK, run({"filter=resource = 'cpu'", "critical=full_avg60 < 1"}, starved()).code);
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, run({"filter=resource = 'cpu'", "critical=full_avg60 = 'unknown'"}, starved()).code);
}

TEST(CheckPressure, AFilterThatMatchesNothingIsUnknown) {
  const result r = run({"filter=resource = 'gpu'"}, starved());
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code);
  EXPECT_NE(std::string::npos, r.message.find("No resource matches the filter")) << r.message;
}

TEST(CheckPressure, WithoutPressureInformationTheReasonIsReported) {
  const result r = run({}, {});
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code);
  EXPECT_EQ("no data here", r.message);
}
