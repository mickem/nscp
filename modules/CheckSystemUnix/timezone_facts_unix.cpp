// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The host's time zone. POSIX throughout: Linux and macOS both keep it behind
// the TZ variable and the /etc/localtime link.

#include <time.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <string>

#include "system_facts.h"

namespace system_facts {
namespace {

// The zone in force at a point in time.
bool zone_at(const std::time_t when, zone_sample &out) {
  tm local{};
  if (localtime_r(&when, &local) == nullptr) return false;
  out.name = local.tm_zone == nullptr ? "" : local.tm_zone;
  out.offset_seconds = local.tm_gmtoff;
  return true;
}

// Where a link points, or empty when it is no link.
std::string link_target(const char *path) {
  char buffer[1024];
  const ssize_t length = ::readlink(path, buffer, sizeof(buffer));
  if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(buffer)) return "";
  return std::string(buffer, static_cast<std::size_t>(length));
}

std::string first_word(const char *path) {
  std::ifstream ifs(path);
  std::string word;
  ifs >> word;
  return word;
}

}  // namespace

std::string zone_name(const std::string &tz, const std::string &localtime_link, const std::string &etc_timezone) {
  const auto below_zoneinfo = [](const std::string &path) -> std::string {
    const std::string marker = "zoneinfo/";
    const std::string::size_type pos = path.rfind(marker);
    return pos == std::string::npos ? "" : path.substr(pos + marker.size());
  };
  if (!tz.empty()) {
    // ":Europe/Stockholm" and "Europe/Stockholm" mean the same.
    const std::string value = tz[0] == ':' ? tz.substr(1) : tz;
    // "/etc/localtime" is the host's own zone, so what names that one names it
    // too. Another file outside the zone database has no name to report.
    if (value != "/etc/localtime") return !value.empty() && value[0] == '/' ? below_zoneinfo(value) : value;
  }
  const std::string linked = below_zoneinfo(localtime_link);
  // A copied /etc/localtime names nothing; Debian keeps the name beside it.
  return linked.empty() ? etc_timezone : linked;
}

host_facts::time_zone make_timezone(const std::string &name, const zone_sample &january, const zone_sample &july) {
  // Summer is whichever half of the year is further ahead of UTC.
  const bool southern = january.offset_seconds > july.offset_seconds;
  const zone_sample &standard = southern ? july : january;
  const zone_sample &daylight = southern ? january : july;
  host_facts::time_zone out;
  out.name = name;
  out.standard = standard.name;
  out.daylight = daylight.name;
  out.has_utc_offset = true;
  out.utc_offset_minutes = standard.offset_seconds / 60;
  return out;
}

host_facts::time_zone read_timezone() {
  const char *tz = std::getenv("TZ");
  // Set but empty is UTC to the C library, not "ask the host". Answered here,
  // as glibc calls it "Universal" on a host without the zone database.
  if (tz != nullptr && *tz == 0) {
    const zone_sample utc{"UTC", 0};
    return make_timezone("UTC", utc, utc);
  }
  const std::string name = zone_name(tz == nullptr ? "" : tz, link_target("/etc/localtime"), first_word("/etc/timezone"));

  // localtime_r() need not look at the zone again by itself.
  ::tzset();
  const std::time_t now = std::time(nullptr);
  tm year{};
  zone_sample january, july;
  bool known = gmtime_r(&now, &year) != nullptr;
  if (known) {
    const std::time_t day = 24 * 60 * 60;
    const std::time_t midnight = now - now % day;
    const std::time_t new_year = midnight - static_cast<std::time_t>(year.tm_yday) * day;
    // Mid-January and mid-July, well clear of any switch.
    known = zone_at(new_year + 14 * day, january) && zone_at(new_year + 195 * day, july);
  }
  if (known) return make_timezone(name, january, july);
  host_facts::time_zone out;
  out.name = name;
  return out;
}

}  // namespace system_facts
