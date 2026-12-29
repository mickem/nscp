// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <IOKit/IOReturn.h>

#include <string>
#include <vector>

#include "smart_data.hpp"

// Seams of the macOS SMART reader (smart_source_darwin.cpp), named so its unit
// test can drive them without a drive that answers.
namespace smart_check {
namespace darwin_source {

// `protocol` from the "Physical Interconnect" of a disk without SMART.
std::string protocol_of_interconnect(const std::string &interconnect);

// Whether a failed call was refused for lack of privileges, or just failed.
smart_state state_of_failure(IOReturn result);

// Shown every page a plug-in was asked for, as it came back and before it is
// decoded: which call, what it returned and the buffer. For
// tools/macos-smart-probe.sh, which prints them so that a decoding that looks
// wrong on somebody's Mac can be checked against the bytes; nothing in the
// agent sets one.
typedef void (*page_observer)(const char *call, IOReturn result, const std::vector<unsigned char> &page);
void set_page_observer(page_observer observer);

}  // namespace darwin_source
}  // namespace smart_check
