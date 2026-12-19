// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>
#include <vector>

#include "vmware_counters.hpp"

// check_vmware_guest: host contention as a VMware guest sees it - CPU stolen
// time, ballooned and host-swapped memory, and the CPU/memory limits,
// reservations and shares the host applies - from the "VM Processor" and
// "VM Memory" performance counter sets VMware Tools installs. These explain
// the "slow VM" whose in-guest CPU and memory checks all read healthy.
//
// The guest is one row: both counter sets describe the same VM, and a single
// record lets one expression weigh steal against ballooning. The record model
// and the arithmetic live in vmware_counters.hpp; the PDH reader in
// vmware_source_win.cpp.
namespace vmware_guest_check {

typedef parsers::where::filter_handler_impl<std::shared_ptr<vmware_guest> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<vmware_guest, filter_obj_handler> filter_type;

// The empty-state message: neither counter set exists.
extern const char no_counters_message[];

// Testable variant: runs the check over records that were already built.
void check_vmware_guest_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                             const std::vector<vmware_guest> &guests);

// Testable variant over one reading of the counter sets.
void check_vmware_guest_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                             const guest_sample &sample);

// Live check (vmware_source_win.cpp): reads the counter sets; CPU stolen time
// is cumulative, so this takes a second.
void check_vmware_guest(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

}  // namespace vmware_guest_check
