// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <check/sensors/sensor_check.hpp>
#include <string>

namespace sensors_check {

// The platform reader (sensors_source_linux.cpp / hardware_source_darwin.cpp).
readout read_sensors();

// Linux: the fan, voltage and frequency channels of every device under a
// hwmon class directory (/sys/class/hwmon). Takes the directory so the unit
// tests can point it at a tree of their own.
readout read_sensors_from(const std::string &hwmon_base);

// Live check.
void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

}  // namespace sensors_check
