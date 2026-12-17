// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <list>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <set>
#include <string>

// check_sensors: the motherboard's fan, voltage and clock sensors. Shared
// between the Windows and Unix CheckSystem modules so the keywords, the
// defaults and the output cannot drift; each module only supplies a reader
// (hwmon on Linux, the LibreHardwareMonitor / OpenHardwareMonitor WMI
// provider on Windows) that fills a `readout`.
namespace sensors_check {

enum class sensor_type { fan, voltage, clock };

std::string type_name(sensor_type type);
// The unit a reading of this type is in: RPM, V or MHz.
std::string type_unit(sensor_type type);

// Locale-neutral rendering of a reading: at most `decimals` decimals, with
// trailing zeros (and a trailing point) dropped.
std::string format_number(double value, int decimals);

// One sensor. Owns everything it exposes as a keyword.
struct sensor {
  std::string name;   // unique, "<chip> <label>" as the reader spells it
  std::string id;     // the source's own identifier ("hwmon2/fan1", "/lpc/nct6798d/fan/0")
  std::string chip;   // the chip or device the sensor sits on
  std::string label;  // the sensor's label on that chip
  sensor_type type;
  // RPM, V or MHz. Unset when the chip has no reading to give - a channel it
  // reports as failed - so that no number is made up for it: every numeric
  // comparison on such a sensor is false and it has no perfdata.
  boost::optional<double> value;
  // The limits configured in the chip, when it has any. hwmon only: the
  // Min/Max the WMI providers publish are the extremes seen since the helper
  // started, not limits.
  boost::optional<double> low_limit;
  boost::optional<double> high_limit;
  bool alarm;          // the chip flags the reading as outside its limits
  bool fault;          // the chip reports the sensor itself as failed
  std::string source;  // "hwmon", "LibreHardwareMonitor" or "OpenHardwareMonitor"

  sensor() : type(sensor_type::fan), alarm(false), fault(false) {}

  std::string get_name() const { return name; }
  std::string get_id() const { return id; }
  std::string get_chip() const { return chip; }
  std::string get_label() const { return label; }
  std::string get_type() const { return type_name(type); }
  std::string get_unit() const { return type_unit(type); }
  std::string get_source() const { return source; }
  boost::optional<double> get_value() const { return value; }
  std::string get_value_text() const;
  boost::optional<long long> get_rpm() const;
  boost::optional<double> get_voltage() const;
  boost::optional<double> get_clock() const;
  boost::optional<double> get_low_limit() const { return low_limit; }
  boost::optional<double> get_high_limit() const { return high_limit; }
  std::string get_low_limit_text() const;
  std::string get_high_limit_text() const;
  // "low" or "high" when the reading is outside the chip's limits, "unknown"
  // when there is no reading, else "ok" (also when the chip has no limits).
  // The agent's own comparison, for the chips that publish limits but no
  // alarm flag.
  std::string get_limit_state() const;
  long long get_alarm() const { return alarm ? 1 : 0; }
  long long get_fault() const { return fault ? 1 : 0; }

  std::string show() const { return name + " (" + get_value_text() + " " + get_unit() + ")"; }
};

typedef std::list<sensor> sensors_type;

// What a reader found. `unavailable` says why there is nothing (no hwmon
// device, the helper is not running, no reader on this platform); the check
// answers UNKNOWN with it rather than reporting an empty list as healthy.
struct readout {
  sensors_type sensors;
  std::string unavailable;
};

// Hands out names that are unique within one readout: the first sensor keeps
// the plain name, later ones get "-1", "-2", ... so that two fans with the
// same label never collapse into one row or one perfdata label.
class unique_names {
  std::set<std::string> seen_;

 public:
  std::string claim(const std::string &name);
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<sensor> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<sensor, filter_obj_handler> filter_type;

// The check, on a readout the caller gathered. Options are parsed before the
// readout is looked at, so `help` works on a host without sensors.
void check_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, const readout &data);

}  // namespace sensors_check
