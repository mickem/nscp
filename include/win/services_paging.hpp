// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <string>

#include <bytes/buffer.hpp>
#include <error/error.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <win/windows.hpp>

namespace win_list_services {
namespace detail {

// Outcome of one EnumServicesStatusEx call. Mirrors the BOOL/GetLastError
// pair plus the two output counters that drive paging decisions.
struct enum_page_status {
  bool success;        // BOOL return cast to bool
  DWORD last_error;    // GetLastError() when !success; ignored otherwise
  DWORD bytes_needed;  // *pcbBytesNeeded
  DWORD count;         // *lpServicesReturned
};

// Drives the EnumServicesStatusEx paging state machine.
//
// fetch is called twice per page:
//   - probe with buf=nullptr, buf_size=0 to discover page size,
//   - bulk with a sized buffer to fetch the page.
// process is called once per filled buffer.
//
// Loops until the SCM signals no more data: success on probe, success on
// bulk, or zero-byte probe with ERROR_MORE_DATA. Throws on any other
// error so callers don't have to.
//
// Fetch:   enum_page_status(LPBYTE buf, DWORD buf_size, DWORD &resume_handle)
// Process: void(const BYTE *buf, DWORD count)
//
// Pulled out of enum_services so the paging logic that regressed in
// #703 / #229 (treating bulk-call ERROR_MORE_DATA as fatal instead of
// paging through it) is unit-testable without a live SCM.
//
// No bulk request is larger than max_enum_buffer: EnumServicesStatusEx
// documents 256 KB as the largest buffer it accepts, and above it the call
// can fail with RPC_X_BAD_STUB_DATA (0x6f7) instead of paging (#703). A
// probe asking for more is served a capped page at a time through the
// resume handle.
constexpr DWORD max_enum_buffer = 256 * 1024;

template <class Fetch, class Process>
void enumerate_paged_services(Fetch fetch, Process process) {
  // The resume handle must persist across iterations: a bulk call that
  // returns ERROR_MORE_DATA hands back an updated handle that the next
  // probe must use. Declaring it inside the loop would reset paging to
  // the start every iteration — the very bug this helper exists to test.
  DWORD handle = 0;
  for (;;) {
    const enum_page_status probe = fetch(nullptr, 0, handle);
    if (probe.success) return;
    if (probe.last_error != ERROR_MORE_DATA) {
      throw nsclient::nsclient_exception("Failed to enumerate service status: " + error::format::from_system(probe.last_error));
    }
    if (probe.bytes_needed == 0) return;

    const DWORD buf_size = (std::min)(probe.bytes_needed, max_enum_buffer);
    const hlp::buffer<BYTE> buf(buf_size + 10);
    const enum_page_status bulk = fetch(buf.get(), buf_size, handle);
    if (!bulk.success && bulk.last_error != ERROR_MORE_DATA) {
      throw nsclient::nsclient_exception("Failed to enumerate service: " + error::format::from_system(bulk.last_error));
    }
    // A page that returned nothing and wants more would repeat forever.
    if (!bulk.success && bulk.count == 0) {
      throw nsclient::nsclient_exception("Failed to enumerate service: no entry fits in a " + std::to_string(buf_size) + " byte buffer");
    }

    process(buf.get(), bulk.count);

    if (bulk.success) return;
  }
}

}  // namespace detail
}  // namespace win_list_services
