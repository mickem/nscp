// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <IOKit/IOReturn.h>

#include <string>

#include "smart_data.hpp"

// Seams of the macOS SMART reader (smart_source_darwin.cpp), named so its unit
// test can drive them without a drive that answers.
namespace smart_check {
namespace darwin_source {

// `protocol` from the "Physical Interconnect" of a disk without SMART.
std::string protocol_of_interconnect(const std::string &interconnect);

// Whether a failed call was refused for lack of privileges, or just failed.
smart_state state_of_failure(IOReturn result);

}  // namespace darwin_source
}  // namespace smart_check
