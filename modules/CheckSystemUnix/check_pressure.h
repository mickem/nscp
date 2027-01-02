// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>
#include <utility>
#include <vector>

#include "pressure.h"

// check_pressure: the kernel's pressure stall information, one row per
// resource. The same figures system.pressure publishes as metrics, read by the
// same reader (pressure.h).
namespace pressure_check {

struct filter_obj {
  pressure::resource data;

  explicit filter_obj(pressure::resource value) : data(std::move(value)) {}

  std::string get_resource() const { return data.name; }
  // A line the kernel did not report (`full` of the cpu before Linux 5.13) has
  // no value, rather than a 0 that would read as "nothing is stalling".
  boost::optional<double> some(double pressure::stall::*window) const { return boost::make_optional(data.has_some, data.some.*window); }
  boost::optional<double> full(double pressure::stall::*window) const { return boost::make_optional(data.has_full, data.full.*window); }

  std::string show() const { return data.name; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

// Testable core: renders and thresholds resources read beforehand. Without
// any the check is UNKNOWN with `unavailable` as the reason.
void check_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                const std::vector<pressure::resource> &resources, const std::string &unavailable);

// Live check.
void check_pressure(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

}  // namespace pressure_check
