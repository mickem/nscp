// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cstdint>
#include <string>

#include "storage_admin.hpp"

namespace nsclient {
namespace core {
namespace storage_export {

// The file `nscp storage export` writes and `nscp storage import` reads. JSON:
//
//   {
//     "format": "nscp-storage-export",
//     "version": 1,
//     "exported_at": 1734567890,          // unix seconds
//     "store": "sqlite",                  // or "file": where it came from
//     "entries": [
//       {
//         "plugin": "WEBServer",          // "" when only the name is known
//         "alias": "",                    // the name an owner known by name only had
//         "context": "web.sessions",
//         "key": "sessions",
//         "value": "...",
//         "value_encoding": "utf8",       // or "base64"
//         "binary_data": false,
//         "private_data": true,
//         "lifetime": "persistent",       // or "transient"
//         "ttl_seconds": 0,               // transient only; 0 is the 30 day default
//         "created": 1734560000,          // unix seconds, 0 = not recorded
//         "last_written": 1734567000,
//         "last_read": 0                  // 0 = never read (or not recorded)
//       }
//     ]
//   }
//
// The value is UTF-8 text when it is valid UTF-8 and not marked binary, and
// base64 otherwise, so any value - NULs and all - comes back byte for byte.
// Private values are included: an export is a backup.
//
// A reader refuses a file of a higher version, and ignores members it does
// not know within the version it reads, so a later version 1 writer may add
// some.
static const char *const format_name = "nscp-storage-export";
static const int format_version = 1;

// Whether a value goes into the file (and a JSON listing) as text.
bool value_is_text(const PB::Storage::Storage_Entry &entry);

std::string write(const record_list &records, const std::string &store, std::int64_t exported_at);
// False, with what is wrong, for anything but a file this version can read;
// records is left alone then.
bool read(const std::string &text, record_list &records, std::string &error);

}  // namespace storage_export
}  // namespace core
}  // namespace nsclient
