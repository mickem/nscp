// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_sensors.h"

#include <nscapi/protobuf/functions_response.hpp>

namespace sensors_check {

void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    check_from(request, response, read_sensors());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to read hardware sensors: " + std::string(e.what()));
  }
}

}  // namespace sensors_check
