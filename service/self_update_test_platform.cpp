// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The platform the self update tests link instead of the real one. Every test
// scripts its own through self_update::seams; these are what a test that
// forgot to would reach, and they refuse, so no test run can start an
// installer or touch a folder's permissions.

#include "self_updater.hpp"

namespace self_update {
namespace platform {

bool supported() { return false; }
bool elevated() { return false; }
bool installed_by_msi() { return false; }
bool protect_folder(const std::string &, std::string &error) {
  error = "unit test platform";
  return false;
}
bool verify_publisher(const std::string &, std::string &, std::string &error) {
  error = "unit test platform";
  return false;
}
bool start_installer(const std::vector<std::string> &, std::string &error) {
  error = "unit test platform";
  return false;
}

}  // namespace platform
}  // namespace self_update
