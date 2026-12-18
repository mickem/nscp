// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The hardware sensors on Linux: the kernel's hwmon class. Every monitoring
// chip a driver is loaded for (a Super I/O chip, a BMC, a GPU, a PSU) is a
// /sys/class/hwmon/hwmon<N> directory holding one file per channel attribute,
// documented in Documentation/hwmon/sysfs-interface.rst:
//
//   fan<N>_input   RPM          in<N>_input   millivolts     freq<N>_input   Hz
//
// each with optional _label, _min, _max, _lcrit, _crit, _alarm, _min_alarm,
// _max_alarm, _lcrit_alarm, _crit_alarm and _fault siblings. The temp<N> channels are
// check_temperature's.

#include <algorithm>
#include <boost/algorithm/string/trim.hpp>
#include <boost/filesystem.hpp>
#include <cctype>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "check_sensors.h"

namespace fs = boost::filesystem;

namespace sensors_check {

namespace {

// The first line of a sysfs attribute, trimmed. False when the file is not
// there or the driver refuses the read (an unpopulated channel answers
// ENODATA or EIO).
bool read_attr(const fs::path &p, std::string &out) {
  boost::system::error_code ec;
  if (!fs::is_regular_file(p, ec)) return false;
  std::ifstream ifs(p.string().c_str());
  if (!ifs.good()) return false;
  std::string line;
  if (!std::getline(ifs, line)) return false;
  boost::algorithm::trim(line);
  out = line;
  return true;
}

// An integer attribute. hwmon values are plain decimal integers, so there is
// no locale to get wrong.
bool read_number(const fs::path &p, long long &out) {
  std::string raw;
  if (!read_attr(p, raw) || raw.empty()) return false;
  try {
    std::size_t used = 0;
    out = std::stoll(raw, &used);
    return used == raw.size();
  } catch (...) {
    return false;
  }
}

bool flag_set(const fs::path &p) {
  long long v = 0;
  return read_number(p, v) && v != 0;
}

struct channel_kind {
  const char *prefix;  // the attribute prefix: fan, in, freq
  sensor_type type;
  // sysfs unit per check unit. A divisor, not a factor: 1248 / 1000.0 is the
  // double nearest to 1.248, the same one a threshold of 1.248 parses to,
  // where 1248 * 0.001 lands one step beside it and `voltage >= 1.248` misses.
  double divisor;
};

const channel_kind kinds[] = {
    {"fan", sensor_type::fan, 1.0},           // RPM
    {"in", sensor_type::voltage, 1000.0},     // millivolt -> volt
    {"freq", sensor_type::clock, 1000000.0},  // hertz -> megahertz
};

// "<prefix><digits>_input" -> the digits; false for anything else, so that
// "in" does not claim "intrusion0_alarm" or "fan" a "fan1_input_extra".
bool channel_number(const std::string &leaf, const std::string &prefix, std::string &num) {
  const std::string tail = "_input";
  if (leaf.size() <= prefix.size() + tail.size()) return false;
  if (leaf.compare(0, prefix.size(), prefix) != 0) return false;
  if (leaf.compare(leaf.size() - tail.size(), tail.size(), tail) != 0) return false;
  num = leaf.substr(prefix.size(), leaf.size() - prefix.size() - tail.size());
  if (num.empty()) return false;
  for (const char c : num) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

// Spaces to underscores, as check_temperature spells its hwmon sensors.
std::string normalize_name(std::string name) {
  std::replace(name.begin(), name.end(), ' ', '_');
  return name;
}

void read_device(const fs::path &dir, const std::string &chip, unique_names &names, sensors_type &out) {
  // Sorted by channel so the order (and the duplicate-name suffixes) does not
  // depend on the directory's iteration order: fan2 before fan10.
  struct found {
    const channel_kind *kind;
    long long number;
    std::string num;
  };
  std::vector<found> channels;
  boost::system::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string leaf = it->path().filename().string();
    for (const channel_kind &k : kinds) {
      std::string num;
      if (!channel_number(leaf, k.prefix, num)) continue;
      found f;
      f.kind = &k;
      f.num = num;
      try {
        f.number = std::stoll(num);
      } catch (...) {
        continue;
      }
      channels.push_back(f);
    }
  }
  std::sort(channels.begin(), channels.end(), [](const found &a, const found &b) {
    if (a.kind != b.kind) return a.kind < b.kind;
    return a.number < b.number;
  });

  for (const found &f : channels) {
    const std::string stem = std::string(f.kind->prefix) + f.num;
    const bool fault = flag_set(dir / (stem + "_fault"));
    long long raw = 0;
    const bool readable = read_number(dir / (stem + "_input"), raw);
    // A channel that cannot be read is left out, unless the chip says why:
    // a failed sensor is exactly what the check is for. It is reported
    // without a reading rather than with a made-up 0.
    if (!readable && !fault) continue;

    sensor s;
    s.type = f.kind->type;
    if (readable) s.value = static_cast<double>(raw) / f.kind->divisor;
    s.chip = chip;
    if (!read_attr(dir / (stem + "_label"), s.label) || s.label.empty()) s.label = stem;
    s.id = dir.filename().string() + "/" + stem;
    s.name = names.claim(normalize_name(chip + "_" + s.label));
    s.source = "hwmon";
    s.fault = fault;

    // The warning limits, or the critical ones on a chip that has only
    // those (many PMBus and PSU drivers), so that limit_state is never "ok"
    // on a reading the chip's own _lcrit_alarm / _crit_alarm would flag.
    long long limit = 0;
    for (const char *attr : {"_min", "_lcrit"}) {
      if (read_number(dir / (stem + attr), limit)) {
        s.low_limit = static_cast<double>(limit) / f.kind->divisor;
        break;
      }
    }
    for (const char *attr : {"_max", "_crit"}) {
      if (read_number(dir / (stem + attr), limit)) {
        s.high_limit = static_cast<double>(limit) / f.kind->divisor;
        break;
      }
    }

    for (const char *flag : {"_alarm", "_min_alarm", "_max_alarm", "_lcrit_alarm", "_crit_alarm"}) {
      if (flag_set(dir / (stem + flag))) s.alarm = true;
    }
    out.push_back(s);
  }
}

}  // namespace

readout read_sensors_from(const std::string &hwmon_base) {
  readout out;
  const fs::path base(hwmon_base);
  boost::system::error_code ec;
  if (!fs::is_directory(base, ec)) {
    out.unavailable = hwmon_base + " does not exist (no hwmon support in this kernel or container)";
    return out;
  }

  std::vector<fs::path> devices;
  for (fs::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->path().filename().string().compare(0, 5, "hwmon") == 0) devices.push_back(it->path());
  }
  // hwmon2 before hwmon10: by number, then by name for anything unexpected.
  std::sort(devices.begin(), devices.end(), [](const fs::path &a, const fs::path &b) {
    const std::string an = a.filename().string(), bn = b.filename().string();
    if (an.size() != bn.size()) return an.size() < bn.size();
    return an < bn;
  });

  unique_names names;
  std::map<std::string, int> chip_count;
  for (const fs::path &dir : devices) {
    std::string chip;
    if (!read_attr(dir / "name", chip) || chip.empty()) chip = dir.filename().string();
    // A second chip of the same kind (two PSUs, two GPUs) gets a numeric
    // suffix; the first keeps the plain name, as in check_temperature.
    const int dup = chip_count[chip]++;
    if (dup > 0) chip += "-" + std::to_string(dup);
    read_device(dir, chip, names, out.sensors);
  }

  if (out.sensors.empty()) {
    out.unavailable = devices.empty() ? "no hwmon device is registered (no sensor driver loaded, or a virtual machine)"
                                      : "no hwmon device exposes a fan, voltage or frequency channel";
  }
  return out;
}

readout read_sensors() { return read_sensors_from("/sys/class/hwmon"); }

}  // namespace sensors_check
