// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_connections on a platform without a reader of its own.

#include <string>

#include "check_connections_internal.hpp"

namespace check_net {
namespace check_connections_internal {

bool read_connection_counts(connection_counts &, std::string &error) {
  error = "check_connections is not implemented on this platform";
  return false;
}

}  // namespace check_connections_internal
}  // namespace check_net
