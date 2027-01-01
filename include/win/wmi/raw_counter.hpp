// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// A counter of a Win32_PerfRawData_* class. Free of Windows headers, so the
// arithmetic is unit-tested on every platform.

#pragma once

#include <cstdint>

namespace wmi_impl {

// The value as it was read, and whether the property is a 32-bit one, which
// starts over at 2^32. WMI hands those over as signed: read as a plain number
// one turns negative at 2^31.
struct raw_counter {
  unsigned long long value = 0;
  bool is_32bit = false;

  static raw_counter from_32bit(const std::uint32_t v) {
    raw_counter c;
    c.value = v;
    c.is_32bit = true;
    return c;
  }
  static raw_counter from_64bit(const unsigned long long v) {
    raw_counter c;
    c.value = v;
    return c;
  }

  long long first() const { return static_cast<long long>(value); }

  // The total to report when the last one was `previous`: a 32-bit counter
  // that started over goes on from where it was. The low 32 bits of a total
  // are the reading it came from, so it is all that has to be remembered. A
  // step of half the range or more between two samples is no traffic but the
  // counter beginning again from 0 (the device was reset), and is reported as
  // it stands, like a 64-bit counter that went down.
  //
  // A reset from above half the range looks like starting over, though, so a
  // caller that can tell passes `reset`: see went_down().
  long long after(const long long previous, const bool reset = false) const {
    if (!is_32bit || reset) return first();
    const std::uint32_t step = static_cast<std::uint32_t>(value) - static_cast<std::uint32_t>(static_cast<unsigned long long>(previous));
    return step < 0x80000000u ? previous + static_cast<long long>(step) : first();
  }

  // Whether this counter shows that the device was reset since `previous`. A
  // 64-bit one does not start over, so it only goes down for that reason - and
  // the 32-bit counters of the same device were then reset with it.
  bool went_down(const long long previous) const { return !is_32bit && first() < previous; }
};

}  // namespace wmi_impl
