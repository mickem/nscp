// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// There is no installer to hand a release to outside Windows: a packaged
// install is the package manager's to update, and the service does not run
// as root. `nscp update` still looks releases up here; it does not install.

#include "self_updater.hpp"

namespace self_update {
namespace platform {

namespace {
const char *const not_supported = "not supported on this platform";
}

bool supported() { return false; }
bool elevated() { return false; }
bool installed_by_msi() { return false; }
bool protect_folder(const std::string &, std::string &error) {
  error = not_supported;
  return false;
}
bool verify_publisher(const std::string &, std::string &, std::string &error) {
  error = not_supported;
  return false;
}
bool start_installer(const std::vector<std::string> &, std::string &error) {
  error = not_supported;
  return false;
}

}  // namespace platform
}  // namespace self_update
