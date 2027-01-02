// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

// What an upgrade keeps of how the service was set up, as a decision free of
// MSI and of the service control manager so it can be unit tested (see
// service_state_test.cpp). ReadServiceState in installer_lib.cpp asks the
// service control manager and then asks here; RestoreServiceStart reads back
// what the two of them handed over.
//
// The package declares the service with automatic start and starts it. On an
// upgrade Windows Installer applies that to the service already there, so a
// service the operator had set to manual or disabled, or had stopped, came
// back automatic and running. The rule now:
//
// - The start type is put back when it was manual or disabled. Automatic needs
//   nothing: it is what the package writes, and leaving it alone also leaves
//   "automatic (delayed start)" as it was, which is a flag beside the start
//   type that the package never touches.
//
// - A service that was stopped is not started. Neither is one that is
//   disabled, whatever it was doing: it cannot be started, and trying would
//   fail the upgrade. (A disabled service can still be running, when it was
//   disabled after it started. The upgrade has to stop it to replace the
//   files, so it ends up stopped - as it would after the next reboot.)
//
// - Anything else - running, starting, paused - is started again, as before.
namespace installer {
namespace service_state {

// The values of SERVICE_*_START and SERVICE_* (winsvc.h), spelled out so this
// header compiles without it.
const unsigned long kStartAuto = 2;
const unsigned long kStartManual = 3;
const unsigned long kStartDisabled = 4;
const unsigned long kStateStopped = 1;
const unsigned long kStateStopPending = 3;

struct decision {
  // The start type to put back after InstallServices; 0 for none.
  unsigned long restore_start;
  // Whether StartServices leaves the service alone.
  bool keep_stopped;

  decision() : restore_start(0), keep_stopped(false) {}
};

inline decision decide(const unsigned long start_type, const unsigned long current_state) {
  decision ret;
  if (start_type == kStartManual || start_type == kStartDisabled) ret.restore_start = start_type;
  ret.keep_stopped = start_type == kStartDisabled || current_state == kStateStopped || current_state == kStateStopPending;
  return ret;
}

inline std::string start_name(const unsigned long start_type) {
  switch (start_type) {
    case kStartAuto:
      return "automatic";
    case kStartManual:
      return "manual";
    case kStartDisabled:
      return "disabled";
    default:
      return "start type " + std::to_string(start_type);
  }
}

// What RestoreServiceStart is handed as CustomActionData: the start type as
// one digit, then the service name. Product.wxs builds it with a formatted
// string ("[PREVIOUS_SERVICE_START][SERVICE_NAME]"), so there is no separator
// a service name could contain.
inline bool parse_restore_data(const std::wstring &data, unsigned long &start_type, std::wstring &service) {
  if (data.size() < 2) return false;
  if (data[0] == L'3')
    start_type = kStartManual;
  else if (data[0] == L'4')
    start_type = kStartDisabled;
  else
    return false;
  service = data.substr(1);
  return true;
}

}  // namespace service_state
}  // namespace installer
