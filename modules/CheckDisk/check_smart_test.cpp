// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_smart.hpp"

#include <gtest/gtest.h>

#include <stdexcept>

// nscapi::plugin_singleton is defined once per test binary: in
// check_disk_io_test.cpp (Windows) or check_disk_unix_test.cpp (Unix).

using smart_check::apply_ata_attributes;
using smart_check::apply_ata_identify;
using smart_check::apply_nvme_health_log;
using smart_check::parse_ata_attributes;
using smart_check::smart_attribute;
using smart_check::smart_drive;
using smart_check::smart_health;
using smart_check::smart_state;

namespace {

typedef std::vector<unsigned char> bytes;

struct ata_row {
  int id;
  int flags;
  int current;
  int worst;
  unsigned long long raw;
  int threshold;
};

// Lays the rows out as the SMART READ DATA / READ THRESHOLDS sectors do.
void make_ata(const std::vector<ata_row> &rows, bytes &data, bytes &thresholds) {
  data.assign(512, 0);
  thresholds.assign(512, 0);
  data[0] = 0x10;
  thresholds[0] = 0x10;
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const std::size_t o = 2 + i * 12;
    const ata_row &r = rows[i];
    data[o] = static_cast<unsigned char>(r.id);
    data[o + 1] = static_cast<unsigned char>(r.flags & 0xFF);
    data[o + 2] = static_cast<unsigned char>((r.flags >> 8) & 0xFF);
    data[o + 3] = static_cast<unsigned char>(r.current);
    data[o + 4] = static_cast<unsigned char>(r.worst);
    for (int b = 0; b < 6; ++b) data[o + 5 + b] = static_cast<unsigned char>((r.raw >> (8 * b)) & 0xFF);
    // Thresholds in reverse order, to prove they are matched by id.
    const std::size_t t = 2 + (rows.size() - 1 - i) * 12;
    thresholds[t] = static_cast<unsigned char>(r.id);
    thresholds[t + 1] = static_cast<unsigned char>(r.threshold);
  }
}

smart_drive healthy_hdd() {
  bytes data, thresholds;
  make_ata({{1, 0x000F, 200, 200, 0, 51},
            {5, 0x0033, 200, 200, 0, 140},
            {9, 0x0032, 90, 90, 0x00AB00001234ULL, 0},  // high bytes are vendor noise
            {12, 0x0032, 100, 100, 321, 0},
            {194, 0x0022, 112, 98, 0x002D0014001FULL, 0},  // 31C, min/max packed above
            {197, 0x0032, 200, 200, 0, 0},
            {198, 0x0030, 100, 253, 0, 0},
            {199, 0x0032, 200, 200, 7, 0}},
           data, thresholds);
  smart_drive d;
  d.drive = "/dev/sda";
  d.model = "WDC WD40EFRX";
  d.protocol = "ata";
  d.state = smart_state::available;
  const bool failed = false;
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), &failed);
  return d;
}

bytes nvme_log() {
  bytes log(512, 0);
  log[0] = 0;                  // critical warning
  log[1] = (273 + 41) & 0xFF;  // 314 K
  log[2] = (273 + 41) >> 8;
  log[3] = 100;    // available spare
  log[4] = 10;     // threshold
  log[5] = 3;      // percentage used
  log[48] = 0x10;  // 16 data units written
  log[112] = 55;   // power cycles
  log[128] = 0x10;
  log[129] = 0x27;  // 10000 power-on hours
  log[144] = 4;     // unsafe shutdowns
  log[176] = 9;     // error log entries
  return log;
}

// An IDENTIFY DEVICE sector with a model and a firmware but no serial. ATA
// strings have the two bytes of each word swapped.
bytes identify_sector(const unsigned rotation, const bool supported, const bool enabled) {
  bytes out(512, 0);
  const auto put = [&out](const std::size_t offset, const std::size_t length, std::string text) {
    text.resize(length, ' ');
    for (std::size_t i = 0; i < length; ++i) out[offset + (i ^ 1u)] = static_cast<unsigned char>(text[i]);
  };
  put(20, 20, "");
  put(46, 8, "SVT02B6Q");
  put(54, 40, "Samsung SSD 870");
  out[164] = supported ? 1 : 0;
  out[170] = enabled ? 1 : 0;
  out[434] = static_cast<unsigned char>(rotation & 0xFF);
  out[435] = static_cast<unsigned char>(rotation >> 8);
  return out;
}

std::string join_lines(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    if (!out.empty()) out += "\n";
    out += r.lines(i).message();
  }
  return out;
}

PB::Common::ResultCode run_check(const std::vector<smart_drive> &drives, const std::vector<std::string> &args,
                                 PB::Commands::QueryResponseMessage::Response &response) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_smart");
  for (const std::string &a : args) request.add_arguments(a);
  smart_check::check_smart_from(request, &response, [&drives]() { return drives; });
  return response.result();
}

}  // namespace

// --- decoders ----------------------------------------------------------------

TEST(SmartAta, ParsesTableAndMatchesThresholdsById) {
  bytes data, thresholds;
  make_ata({{5, 0x0033, 100, 100, 12, 36}, {194, 0x0022, 60, 50, 40, 0}}, data, thresholds);
  const std::vector<smart_attribute> a = parse_ata_attributes(data, thresholds);
  ASSERT_EQ(a.size(), 2u);
  EXPECT_EQ(a[0].id, 5);
  EXPECT_EQ(a[0].name, "Reallocated_Sector_Ct");
  EXPECT_TRUE(a[0].prefailure());
  EXPECT_EQ(a[0].current, 100);
  EXPECT_EQ(a[0].raw, 12u);
  EXPECT_EQ(a[0].threshold, 36);
  EXPECT_FALSE(a[0].failing_now());
  EXPECT_EQ(a[1].name, "Temperature_Celsius");
  EXPECT_FALSE(a[1].prefailure());
  EXPECT_EQ(a[1].threshold, 0);
}

TEST(SmartAta, ThresholdsAreOptional) {
  bytes data, thresholds;
  make_ata({{5, 0x0033, 1, 1, 0, 36}}, data, thresholds);
  const std::vector<smart_attribute> a = parse_ata_attributes(data, bytes());
  ASSERT_EQ(a.size(), 1u);
  EXPECT_EQ(a[0].threshold, 0);
  EXPECT_FALSE(a[0].failing_now());  // no threshold, never failing
}

TEST(SmartAta, RejectsShortBuffer) { EXPECT_THROW(parse_ata_attributes(bytes(100, 0), bytes()), std::invalid_argument); }

TEST(SmartAta, UnknownAttributeGetsGenericName) { EXPECT_EQ(smart_check::attribute_name(123), "Attribute_123"); }

TEST(SmartAta, DerivesCountersAndMeasurements) {
  const smart_drive d = healthy_hdd();
  EXPECT_EQ(d.health, smart_health::passed);
  EXPECT_EQ(d.temperature, 31);
  EXPECT_EQ(d.power_on_hours, 0x1234);  // low 32 bits only
  EXPECT_EQ(d.power_cycles, 321);
  EXPECT_EQ(d.reallocated_sectors, 0);
  EXPECT_EQ(d.crc_errors, 7);
  EXPECT_EQ(d.wear, smart_check::not_reported);  // an HDD has no life-left attribute
  EXPECT_EQ(d.get_failing_attributes(), 0);
  EXPECT_EQ(d.get_summary(), "PASSED, 31C");
}

TEST(SmartAta, WearIsNotGuessedFromAttributes) {
  // 233 is NAND gigabytes written on some WD/SanDisk SSDs, with a normalised
  // value that stays at 100: read as "life remaining" it showed 0% worn forever.
  bytes data, thresholds;
  make_ata({{233, 0x0032, 100, 100, 41250, 0}, {177, 0x0013, 5, 5, 120, 0}}, data, thresholds);
  smart_drive d;
  d.media = "ssd";
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), nullptr);
  EXPECT_EQ(d.wear, smart_check::not_reported);
}

namespace {
// Device Statistics log 04h as SMART READ LOG returns 8 sectors: page 07h at 3584.
bytes device_statistics(const unsigned char used, const unsigned char flags) {
  bytes log(8 * 512, 0);
  const std::size_t page = 7 * 512;
  log[page] = 0x01;  // revision 0001h
  log[page + 2] = 0x07;
  log[page + 8] = used;
  log[page + 15] = flags;
  return log;
}
}  // namespace

TEST(SmartAta, EnduranceUsedFromDeviceStatistics) {
  using smart_check::endurance_used_from_device_statistics;
  EXPECT_EQ(endurance_used_from_device_statistics(device_statistics(7, 0xC0)), 7);
  EXPECT_EQ(endurance_used_from_device_statistics(device_statistics(0, 0xC0)), 0);      // new drive
  EXPECT_EQ(endurance_used_from_device_statistics(device_statistics(130, 0xC0)), 130);  // past its rating
}

TEST(SmartAta, EnduranceUsedNeedsAValidStatistic) {
  using smart_check::endurance_used_from_device_statistics;
  using smart_check::not_reported;
  EXPECT_EQ(endurance_used_from_device_statistics(device_statistics(7, 0x80)), not_reported);  // supported, not valid
  EXPECT_EQ(endurance_used_from_device_statistics(device_statistics(7, 0x00)), not_reported);  // not supported
  bytes wrong_page = device_statistics(7, 0xC0);
  wrong_page[7 * 512 + 2] = 0x06;
  EXPECT_EQ(endurance_used_from_device_statistics(wrong_page), not_reported);
  bytes wrong_revision = device_statistics(7, 0xC0);
  wrong_revision[7 * 512] = 0x02;
  EXPECT_EQ(endurance_used_from_device_statistics(wrong_revision), not_reported);
  EXPECT_EQ(endurance_used_from_device_statistics(bytes(512, 0)), not_reported);  // page 07h missing
  EXPECT_EQ(endurance_used_from_device_statistics(bytes()), not_reported);
}

TEST(SmartAta, MediaFromRotationRate) {
  EXPECT_EQ(smart_check::detail::media_from_rotation_rate(1), "ssd");
  EXPECT_EQ(smart_check::detail::media_from_rotation_rate(7200), "hdd");
  EXPECT_EQ(smart_check::detail::media_from_rotation_rate(0), "unknown");
  EXPECT_EQ(smart_check::detail::media_from_rotation_rate(0x0002), "unknown");  // reserved
  EXPECT_EQ(smart_check::detail::media_from_rotation_rate(0xFFFF), "unknown");  // reserved
}

TEST(SmartAta, SgTransportFailure) {
  using smart_check::detail::sg_transport_failed;
  EXPECT_FALSE(sg_transport_failed(0, 0));
  EXPECT_FALSE(sg_transport_failed(0, 0x08));   // DRIVER_SENSE: sense data came back, as CK_COND asks
  for (unsigned code = 1; code <= 7; ++code) {  // DRIVER_BUSY .. DRIVER_HARD
    EXPECT_TRUE(sg_transport_failed(0, code)) << code;
    EXPECT_TRUE(sg_transport_failed(0, code | 0x08)) << code;
  }
  EXPECT_TRUE(sg_transport_failed(7, 0));  // DID_ERROR
}

TEST(SmartAta, ReadFailureStateByBus) {
  using smart_check::detail::ata_read_failure_state;
  // Only an ATA/SATA disk that did not simply refuse is an error (and warns).
  EXPECT_EQ(ata_read_failure_state(true, false), smart_state::error);
  EXPECT_EQ(ata_read_failure_state(true, true), smart_state::unsupported);
  // USB, SD, SAS, iSCSI, RAID: whatever the failure, the device has no ATA SMART to offer.
  EXPECT_EQ(ata_read_failure_state(false, false), smart_state::unsupported);
  EXPECT_EQ(ata_read_failure_state(false, true), smart_state::unsupported);
}

TEST(SmartAta, ImplausibleTemperatureIsNotReported) {
  bytes data, thresholds;
  make_ata({{194, 0x0022, 100, 100, 0xFA, 0}}, data, thresholds);
  smart_drive d;
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), nullptr);
  EXPECT_EQ(d.temperature, smart_check::not_reported);
}

TEST(SmartAta, StatusFailedWins) {
  bytes data, thresholds;
  make_ata({{5, 0x0033, 100, 100, 0, 36}}, data, thresholds);
  smart_drive d;
  d.state = smart_state::available;
  const bool failed = true;
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), &failed);
  EXPECT_EQ(d.health, smart_health::failed);
  EXPECT_EQ(d.get_predict_failure(), 1);
}

TEST(SmartAta, FailingPrefailAttributeWithoutStatusIsFailed) {
  bytes data, thresholds;
  make_ata({{5, 0x0033, 30, 30, 1800, 36}, {197, 0x0032, 200, 200, 8, 0}}, data, thresholds);
  smart_drive d;
  d.state = smart_state::available;
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), nullptr);
  EXPECT_EQ(d.health, smart_health::failed);
  EXPECT_EQ(d.get_failing_attributes(), 1);
  EXPECT_EQ(d.get_failing_list(), "Reallocated_Sector_Ct");
  EXPECT_EQ(d.get_summary(), "FAILED: Reallocated_Sector_Ct failing, 1800 reallocated, 8 pending");
}

TEST(SmartAta, FailingOldAgeAttributeIsNotAFailedDrive) {
  bytes data, thresholds;
  make_ata({{190, 0x0022, 30, 30, 70, 45}}, data, thresholds);  // too hot, old-age
  smart_drive d;
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), nullptr);
  EXPECT_EQ(d.health, smart_health::passed);
  EXPECT_EQ(d.get_failing_attributes(), 1);
}

TEST(SmartAta, IdentifyStringsAreByteSwapped) {
  const unsigned char words[] = {'D', 'W', ' ', 'C', 'D', 'W', ' ', ' '};
  EXPECT_EQ(smart_check::detail::ata_string(words, sizeof(words)), "WDC WD");
}

TEST(SmartAta, IdentifyDescribesTheDrive) {
  smart_drive d;
  d.serial = "from the registry";
  EXPECT_TRUE(apply_ata_identify(d, identify_sector(0x0001, true, true)));
  EXPECT_EQ(d.model, "Samsung SSD 870");
  EXPECT_EQ(d.firmware, "SVT02B6Q");
  EXPECT_EQ(d.media, "ssd");
  // The sector leaves the serial blank, so what was known stays.
  EXPECT_EQ(d.serial, "from the registry");
  EXPECT_TRUE(apply_ata_identify(d, identify_sector(5400, true, true)));
  EXPECT_EQ(d.media, "hdd");
}

TEST(SmartAta, IdentifySaysWhetherThereIsSmartToAskFor) {
  smart_drive without;
  EXPECT_FALSE(apply_ata_identify(without, identify_sector(1, false, false)));
  EXPECT_EQ(without.state, smart_state::unsupported);
  EXPECT_EQ(without.error, "drive does not implement SMART");
  smart_drive disabled;
  EXPECT_FALSE(apply_ata_identify(disabled, identify_sector(1, true, false)));
  EXPECT_EQ(disabled.state, smart_state::error);
  EXPECT_NE(disabled.error.find("SMART is disabled"), std::string::npos);
  smart_drive d;
  EXPECT_THROW(apply_ata_identify(d, bytes(100, 0)), std::invalid_argument);
}

TEST(SmartData, ABlankPageIsNotAHealthLog) {
  EXPECT_TRUE(smart_check::detail::is_blank(bytes(512, 0)));
  EXPECT_FALSE(smart_check::detail::is_blank(nvme_log()));
}

TEST(SmartAta, ReturnStatusRegisters) {
  EXPECT_EQ(smart_check::detail::ata_status_from_registers(0x4F, 0xC2), 0);
  EXPECT_EQ(smart_check::detail::ata_status_from_registers(0xF4, 0x2C), 1);
  EXPECT_EQ(smart_check::detail::ata_status_from_registers(0x00, 0x00), -1);
}

TEST(SmartAta, ReturnStatusFromDescriptorSense) {
  unsigned char sense[22] = {0x72, 0x01, 0x00, 0x1D, 0, 0, 0, 14, 0x09, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF4, 0x00, 0x2C, 0xA0, 0x50};
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense, sizeof(sense)), 1);
  sense[17] = 0x4F;
  sense[19] = 0xC2;
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense, sizeof(sense)), 0);
}

TEST(SmartAta, ReturnStatusFromFixedSense) {
  unsigned char sense[18] = {0x70, 0, 0x01, 0, 0x50, 0, 0, 10, 0x00, 0x00, 0x4F, 0xC2, 0, 0x1D, 0, 0, 0, 0};
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense, sizeof(sense)), 0);
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense, 4), -1);
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(nullptr, 0), -1);
}

TEST(SmartNvme, DecodesHealthLog) {
  smart_drive d;
  d.state = smart_state::available;
  apply_nvme_health_log(d, nvme_log());
  EXPECT_EQ(d.health, smart_health::passed);
  EXPECT_EQ(d.media, "ssd");
  EXPECT_EQ(d.temperature, 41);
  EXPECT_EQ(d.available_spare, 100);
  EXPECT_EQ(d.available_spare_threshold, 10);
  EXPECT_EQ(d.wear, 3);
  EXPECT_EQ(d.data_written, 16LL * 512000);
  EXPECT_EQ(d.data_read, 0);
  EXPECT_EQ(d.power_cycles, 55);
  EXPECT_EQ(d.power_on_hours, 10000);
  EXPECT_EQ(d.unsafe_shutdowns, 4);
  EXPECT_EQ(d.error_log_entries, 9);
  EXPECT_EQ(d.media_errors, 0);
  EXPECT_EQ(d.get_summary(), "PASSED, 41C, 3% worn");
}

TEST(SmartNvme, CriticalWarningFails) {
  bytes log = nvme_log();
  log[0] = 0x05;  // spare below threshold + reliability degraded
  smart_drive d;
  d.state = smart_state::available;
  apply_nvme_health_log(d, log);
  EXPECT_EQ(d.health, smart_health::failed);
  EXPECT_EQ(d.get_critical_warning_text(), "available spare below threshold, reliability degraded");
}

TEST(SmartNvme, HugeCounterSaturates) {
  bytes log = nvme_log();
  log[48 + 8] = 1;  // high half of data units written
  smart_drive d;
  apply_nvme_health_log(d, log);
  EXPECT_GT(d.data_written, 0);
}

TEST(SmartNvme, RejectsShortLog) {
  smart_drive d;
  EXPECT_THROW(apply_nvme_health_log(d, bytes(64, 0)), std::invalid_argument);
}

TEST(SmartSummary, NotReadable) {
  smart_drive d;
  d.state = smart_state::denied;
  d.error = "permission denied";
  EXPECT_EQ(d.get_summary(), "SMART not readable: permission denied");
  d.state = smart_state::unsupported;
  d.error = "virtual disk";
  EXPECT_EQ(d.get_summary(), "SMART not supported (virtual disk)");
}

// --- the check ---------------------------------------------------------------

TEST(SmartCheck, HealthyDrivesAreOk) {
  smart_drive nvme;
  nvme.drive = "/dev/nvme0";
  nvme.model = "Samsung SSD 980";
  nvme.state = smart_state::available;
  apply_nvme_health_log(nvme, nvme_log());
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({healthy_hdd(), nvme}, {}, response), PB::Common::ResultCode::OK);
  EXPECT_EQ(join_lines(response), "OK: /dev/sda (WDC WD40EFRX): PASSED, 31C, /dev/nvme0 (Samsung SSD 980): PASSED, 41C, 3% worn");
}

TEST(SmartCheck, ReallocatedSectorsWarn) {
  smart_drive d = healthy_hdd();
  d.reallocated_sectors = 8;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({d}, {}, response), PB::Common::ResultCode::WARNING);
  EXPECT_NE(join_lines(response).find("/dev/sda (WDC WD40EFRX): PASSED: 8 reallocated, 31C"), std::string::npos) << join_lines(response);
}

TEST(SmartCheck, PredictedFailureIsCritical) {
  smart_drive d = healthy_hdd();
  d.health = smart_health::failed;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({d}, {}, response), PB::Common::ResultCode::CRITICAL);
}

TEST(SmartCheck, UnsupportedDrivesAreFilteredOut) {
  smart_drive vm;
  vm.drive = "/dev/vda";
  vm.protocol = "virtual";
  vm.state = smart_state::unsupported;
  vm.error = "virtual disk";
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({vm}, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(join_lines(response).find("No drives with SMART data found"), std::string::npos) << join_lines(response);

  PB::Commands::QueryResponseMessage::Response ok_response;
  EXPECT_EQ(run_check({vm}, {"empty-state=ok"}, ok_response), PB::Common::ResultCode::OK);

  // Listed on request, an unsupported drive is not a problem.
  PB::Commands::QueryResponseMessage::Response listed;
  EXPECT_EQ(run_check({vm}, {"filter=none", "top-syntax=${list}"}, listed), PB::Common::ResultCode::OK);
  EXPECT_EQ(join_lines(listed), "/dev/vda: SMART not supported (virtual disk)");
}

namespace {
smart_drive unreadable_drive(const smart_state state, const std::string &device, const std::string &error) {
  smart_drive d;
  d.drive = device;
  d.model = "ST4000";
  d.state = state;
  d.error = error;
  return d;
}

int perf_count(const PB::Commands::QueryResponseMessage::Response &r) {
  int n = 0;
  for (int i = 0; i < r.lines_size(); ++i) n += r.lines(i).perf_size();
  return n;
}
}  // namespace

TEST(SmartCheck, AccessDeniedIsUnknownWithoutPerformanceData) {
  // An unelevated agent has checked nothing: no status, no placeholder perfdata.
  const smart_drive a =
      unreadable_drive(smart_state::denied, "\\\\.\\PhysicalDrive0", "access denied opening \\\\.\\PhysicalDrive0 (the agent must run elevated)");
  const smart_drive b =
      unreadable_drive(smart_state::denied, "\\\\.\\PhysicalDrive1", "access denied opening \\\\.\\PhysicalDrive1 (the agent must run elevated)");
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({a, b}, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response),
            "SMART data could not be read: \\\\.\\PhysicalDrive0 (ST4000): access denied opening \\\\.\\PhysicalDrive0 (the agent must run "
            "elevated), \\\\.\\PhysicalDrive1 (ST4000): access denied opening \\\\.\\PhysicalDrive1 (the agent must run elevated)");
  EXPECT_EQ(perf_count(response), 0);
}

TEST(SmartCheck, ReadErrorIsUnknownWithoutPerformanceData) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({unreadable_drive(smart_state::error, "/dev/sdb", "SMART READ DATA failed: SG_IO failed: Input/output error")}, {}, response),
            PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "SMART data could not be read: /dev/sdb (ST4000): SMART READ DATA failed: SG_IO failed: Input/output error");
  EXPECT_EQ(perf_count(response), 0);
}

TEST(SmartCheck, OneUnreadableDriveMakesTheCheckUnknown) {
  // Next to a healthy drive too: the unread one may be the failing one, and
  // an OK would vouch for it.
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({healthy_hdd(), unreadable_drive(smart_state::error, "/dev/sdb", "SMART is disabled on the drive")}, {}, response),
            PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(perf_count(response), 0);
}

TEST(SmartCheck, UnreadableDriveTheFilterDropsDoesNotCount) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(
      run_check({healthy_hdd(), unreadable_drive(smart_state::denied, "/dev/sdb", "permission denied on /dev/sdb")}, {"filter=drive = '/dev/sda'"}, response),
      PB::Common::ResultCode::OK)
      << join_lines(response);
  EXPECT_GT(perf_count(response), 0);
}

TEST(SmartCheck, ShortThresholdBoundsTemperature) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({healthy_hdd()}, {"-w", "30", "-c", "50"}, response), PB::Common::ResultCode::WARNING) << join_lines(response);
  PB::Commands::QueryResponseMessage::Response hot;
  EXPECT_EQ(run_check({healthy_hdd()}, {"-w", "20", "-c", "30"}, hot), PB::Common::ResultCode::CRITICAL) << join_lines(hot);
  // -w keeps the rest of the default warning.
  smart_drive d = healthy_hdd();
  d.pending_sectors = 2;
  PB::Commands::QueryResponseMessage::Response pending;
  EXPECT_EQ(run_check({d}, {"-w", "60"}, pending), PB::Common::ResultCode::WARNING) << join_lines(pending);
}

TEST(SmartCheck, ValuedBooleanAndKeywordsOverRestStyleArguments) {
  smart_drive d = healthy_hdd();
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(
      run_check({d}, {"warning=none", "critical=predict_failure = 1", "detail-syntax=${drive}|${health}|${temperature}|${crc_errors}", "top-syntax=${list}"},
                response),
      PB::Common::ResultCode::OK);
  EXPECT_EQ(join_lines(response), "/dev/sda|PASSED|31|7");
}

TEST(SmartCheck, ReaderIsNotCalledForBadOptions) {
  bool called = false;
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_smart");
  request.add_arguments("warning=no_such_keyword > 1");
  PB::Commands::QueryResponseMessage::Response response;
  smart_check::check_smart_from(request, &response, [&called]() {
    called = true;
    return std::vector<smart_drive>();
  });
  EXPECT_FALSE(called);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
}

// --- review fixes: verdict, open failures, virtual disks, WMI ----------------

TEST(SmartAta, PassedStatusIsTheVerdict) {
  // A pre-failure attribute at its threshold under a PASSED RETURN STATUS
  // leaves the drive PASSED, and still counts as failing (which warns).
  bytes data, thresholds;
  make_ata({{5, 0x0033, 30, 30, 1800, 36}}, data, thresholds);
  smart_drive d;
  d.drive = "/dev/sda";
  d.state = smart_state::available;
  const bool failed = false;
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), &failed);
  EXPECT_EQ(d.health, smart_health::passed);
  EXPECT_EQ(d.get_failing_attributes(), 1);
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check({d}, {}, response), PB::Common::ResultCode::WARNING) << join_lines(response);
}

// ============================================================================
// The table of an Apple SSD, as an "APPLE SSD TS0128F" in a MacBookAir6,1
// returned it through the macOS plug-in (attributes and thresholds, the part
// of each sector up to its last attribute). macOS and the drive's own RETURN
// STATUS call this drive healthy.
// ============================================================================

namespace {
std::vector<unsigned char> sector_from_hex(const std::string &hex) {
  std::vector<unsigned char> out(512, 0);
  for (std::size_t i = 0; i + 1 < hex.size() && i / 2 < out.size(); i += 2) out[i / 2] = static_cast<unsigned char>(std::stoi(hex.substr(i, 2), nullptr, 16));
  return out;
}
std::vector<unsigned char> apple_ssd_values() {
  return sector_from_hex(
      "28000100000064000000000000640500"
      "00006400000000000064090000006448"
      "0000000000640c00000064e80d000000"
      "0064a9080064640009001e3c010aad10"
      "00c4c41d007f00020064c00000006429"
      "000000000064c200002f64350011004d"
      "0064c50000646400000000000064c700"
      "00006400000000000064ae00000064b3"
      "d52200000064af00000064bc8a160000"
      "00640000070000002900000000000000"
      "29000000000000002900000000000000"
      "29000000000000002900000000000000"
      "29000000000000000000000000000000"
      "c5ef00008154780040bc43bc00000000");
}
std::vector<unsigned char> apple_ssd_thresholds() {
  return sector_from_hex(
      "28000164000000000000000000000564"
      "00000000000000000000096400000000"
      "0000000000000c640000000000000000"
      "0000a90a00000000000000000000ad64"
      "00000000000000000000c06400000000"
      "000000000000c2640000000000000000"
      "0000c56400000000000000000000c764"
      "00000000000000000000ae6400000000"
      "000000000000af640000000000000000");
}
const smart_attribute *attribute(const smart_drive &d, const int id) {
  for (const smart_attribute &a : d.attributes) {
    if (a.id == id) return &a;
  }
  return nullptr;
}
}  // namespace

TEST(SmartAta, AnAppleSsdTableDecodesAsTheDriveWroteIt) {
  const std::vector<smart_attribute> a = parse_ata_attributes(apple_ssd_values(), apple_ssd_thresholds());
  ASSERT_GE(a.size(), 12u);
  // 1 Raw_Read_Error_Rate: no flags, a value of 0 under a threshold of 100.
  EXPECT_EQ(a[0].id, 1);
  EXPECT_EQ(a[0].flags, 0);
  EXPECT_EQ(a[0].current, 0);
  EXPECT_EQ(a[0].worst, 100);
  EXPECT_EQ(a[0].threshold, 100);
  // 169 and 173 are the two the drive flags, with thresholds that read like one.
  EXPECT_EQ(a[4].id, 169);
  EXPECT_EQ(a[4].flags, 0x08);
  EXPECT_EQ(a[4].current, 100);
  EXPECT_EQ(a[4].threshold, 10);
  EXPECT_EQ(a[5].id, 173);
  EXPECT_EQ(a[5].current, 196);
  EXPECT_EQ(a[5].threshold, 100);
}

TEST(SmartAta, AnAppleSsdIsNotFailingByThresholdsItDoesNotMean) {
  smart_drive d;
  d.model = "APPLE SSD TS0128F";
  const bool failed = false;
  apply_ata_attributes(d, parse_ata_attributes(apple_ssd_values(), apple_ssd_thresholds()), &failed);

  EXPECT_EQ(d.health, smart_health::passed);
  EXPECT_EQ(d.get_failing_attributes(), 0) << d.get_failing_list();
  EXPECT_EQ(d.temperature, 53);
  EXPECT_EQ(d.power_on_hours, 72);
  EXPECT_EQ(d.power_cycles, 3560);
  EXPECT_EQ(d.pending_sectors, 0);
  EXPECT_EQ(d.reallocated_sectors, 0);
  // The thresholds are still shown as the drive gave them.
  const smart_attribute *temperature = attribute(d, 194);
  ASSERT_NE(temperature, nullptr);
  EXPECT_EQ(temperature->current, 47);
  EXPECT_EQ(temperature->threshold, 100);
  EXPECT_FALSE(temperature->threshold_meant);
  // 174 and 175 count megabytes read and written on these drives.
  const smart_attribute *reads = attribute(d, 174);
  ASSERT_NE(reads, nullptr);
  EXPECT_EQ(reads->name, "Host_Reads_MiB");
  EXPECT_EQ(reads->raw, 2282931u);
  ASSERT_NE(attribute(d, 175), nullptr);
  EXPECT_EQ(attribute(d, 175)->name, "Host_Writes_MiB");
}

TEST(SmartAta, AnAppleSsdStillFailsOnAnAttributeItFlags) {
  // 173 is flagged, and its threshold of 100 is one the value (196) clears.
  std::vector<unsigned char> values = apple_ssd_values();
  values[2 + 5 * 12 + 3] = 90;
  smart_drive d;
  d.model = "APPLE SSD TS0128F";
  const bool failed = false;
  apply_ata_attributes(d, parse_ata_attributes(values, apple_ssd_thresholds()), &failed);
  EXPECT_EQ(d.get_failing_attributes(), 1);
  EXPECT_EQ(d.get_failing_list(), "Wear_Leveling_Count");
}

TEST(SmartAta, TheSameTableOnAnyOtherDriveIsJudgedByTheStandard) {
  // The exemption is the Apple drives' own; a threshold is a threshold elsewhere.
  smart_drive d;
  d.model = "Some Other SSD";
  const bool failed = false;
  apply_ata_attributes(d, parse_ata_attributes(apple_ssd_values(), apple_ssd_thresholds()), &failed);
  EXPECT_EQ(d.get_failing_attributes(), 2) << d.get_failing_list();
  ASSERT_NE(attribute(d, 174), nullptr);
  EXPECT_EQ(attribute(d, 174)->name, "Unexpect_Power_Loss_Ct");
}

TEST(SmartAta, OpenFailureStateByBus) {
  using smart_check::detail::open_failure_state;
  EXPECT_EQ(open_failure_state(true, true), smart_state::denied);
  EXPECT_EQ(open_failure_state(true, false), smart_state::error);
  // USB, SAS, RAID, unknown: not a drive SMART is read from, whatever the open said.
  EXPECT_EQ(open_failure_state(false, true), smart_state::unsupported);
  EXPECT_EQ(open_failure_state(false, false), smart_state::unsupported);
}

TEST(SmartAta, VirtualDiskModels) {
  using smart_check::detail::is_virtual_disk_model;
  for (const char *m : {"Msft Virtual Disk", "Virtual HD", "VMware Virtual disk", "QEMU HARDDISK", "VBOX HARDDISK", "Xen PVDISK", "Red Hat VirtIO"}) {
    EXPECT_TRUE(is_virtual_disk_model(m)) << m;
  }
  for (const char *m : {"WDC WD40EFRX-68N32N0", "Samsung SSD 980 1TB", "ST4000DM004-2CV104", "INTEL SSDSC2KB960G8", ""}) {
    EXPECT_FALSE(is_virtual_disk_model(m)) << m;
  }
}

TEST(SmartWmi, NothingUsableLeavesTheDriveAlone) {
  smart_drive d;
  d.state = smart_state::error;
  d.error = "SMART read failed";
  // No status row and no data, or data that does not decode: unchanged.
  EXPECT_FALSE(smart_check::apply_failure_predict(d, false, false, bytes(), bytes()));
  EXPECT_FALSE(smart_check::apply_failure_predict(d, false, false, bytes(40, 1), bytes()));
  bytes empty_table(512, 0);  // decodes, but holds no attribute
  EXPECT_FALSE(smart_check::apply_failure_predict(d, false, false, empty_table, bytes()));
  EXPECT_EQ(d.state, smart_state::error);
  EXPECT_EQ(d.error, "SMART read failed");
}

TEST(SmartWmi, StatusAloneIsAVerdict) {
  smart_drive d;
  d.state = smart_state::unsupported;
  EXPECT_TRUE(smart_check::apply_failure_predict(d, true, true, bytes(), bytes()));
  EXPECT_EQ(d.state, smart_state::available);
  EXPECT_EQ(d.source, "wmi");
  EXPECT_EQ(d.health, smart_health::failed);
}

TEST(SmartWmi, AttributesWithoutStatus) {
  bytes data, thresholds;
  make_ata({{5, 0x0033, 100, 100, 3, 36}}, data, thresholds);
  smart_drive d;
  d.state = smart_state::unsupported;
  EXPECT_TRUE(smart_check::apply_failure_predict(d, false, false, data, thresholds));
  EXPECT_EQ(d.state, smart_state::available);
  EXPECT_EQ(d.health, smart_health::passed);
  EXPECT_EQ(d.reallocated_sectors, 3);
}

// --- names and rendering ---------------------------------------------------------

TEST(SmartAta, AttributesCarryTheNamesSmartctlPrints) {
  // An operator searches for an attribute as other tools show it, and several
  // ids share a name on purpose (173/177, 170/232, 193/225).
  using smart_check::attribute_name;
  EXPECT_EQ(attribute_name(1), "Raw_Read_Error_Rate");
  EXPECT_EQ(attribute_name(9), "Power_On_Hours");
  EXPECT_EQ(attribute_name(173), "Wear_Leveling_Count");
  EXPECT_EQ(attribute_name(177), "Wear_Leveling_Count");
  EXPECT_EQ(attribute_name(187), "Reported_Uncorrect");
  EXPECT_EQ(attribute_name(197), "Current_Pending_Sector");
  EXPECT_EQ(attribute_name(198), "Offline_Uncorrectable");
  EXPECT_EQ(attribute_name(199), "UDMA_CRC_Error_Count");
  EXPECT_EQ(attribute_name(254), "Free_Fall_Sensor");
}

TEST(SmartDrive, AttributeListIsInTableOrderWithRawValues) {
  smart_drive d;
  EXPECT_EQ(d.get_attribute_list(), "");
  bytes data, thresholds;
  make_ata({{197, 0x0032, 200, 200, 3, 0}, {5, 0x0033, 100, 100, 12, 36}, {250, 0x0032, 1, 1, 0xFFFFFFFFFFFFULL, 0}}, data, thresholds);
  apply_ata_attributes(d, parse_ata_attributes(data, thresholds), nullptr);
  // The raw value is the whole 48 bits, not the low 32 the counters use.
  EXPECT_EQ(d.get_attribute_list(), "Current_Pending_Sector=3, Reallocated_Sector_Ct=12, Attribute_250=281474976710655");
}

TEST(SmartDrive, HealthNames) {
  EXPECT_EQ(smart_check::to_string(smart_health::passed), "PASSED");
  EXPECT_EQ(smart_check::to_string(smart_health::failed), "FAILED");
  EXPECT_EQ(smart_check::to_string(smart_health::unknown), "UNKNOWN");
}

TEST(SmartAta, SenseDataWithoutAnAtaDescriptorIsNoVerdict) {
  // Descriptor-format sense whose only descriptor is not the ATA status one
  // (09h): walked past and reported as "no answer", never as a passed drive.
  std::vector<unsigned char> sense(32, 0);
  sense[0] = 0x72;
  sense[7] = 12;    // additional length
  sense[8] = 0x00;  // an "information" descriptor
  sense[9] = 0x0A;
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense.data(), sense.size()), -1);

  // The same with the ATA descriptor behind it is found by that walk.
  sense[7] = 12 + 14;
  sense.resize(64, 0);
  sense[20] = 0x09;
  sense[21] = 0x0C;
  sense[20 + 9] = 0xF4;
  sense[20 + 11] = 0x2C;
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense.data(), sense.size()), 1);

  // A response code that is no sense format at all.
  sense[0] = 0x01;
  EXPECT_EQ(smart_check::detail::ata_status_from_sense(sense.data(), sense.size()), -1);
}
