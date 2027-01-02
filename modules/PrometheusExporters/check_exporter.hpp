// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <nscapi/protobuf/command.hpp>
#include <vector>

#include "exporter_scrape.hpp"

namespace exporters {

// check_exporter: one record per configured exporter - whether a scrape
// through the same path the web server uses is answered.
void check_exporter(const std::vector<target_config> &targets, const scraper &scrape,
                    const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

}  // namespace exporters
