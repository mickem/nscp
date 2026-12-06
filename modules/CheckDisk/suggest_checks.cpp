// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "suggest_checks.hpp"

#include <cctype>
#include <set>

namespace suggest_checks {

namespace {
bool drive_letter(const std::string &drive) {
  return (drive.size() == 2 || (drive.size() == 3 && drive[2] == '\\')) && std::isalpha(static_cast<unsigned char>(drive[0])) && drive[1] == ':';
}

std::string size_text(const unsigned long long bytes) {
  const char *const units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < 5) {
    value /= 1024.0;
    ++unit;
  }
  const unsigned long long whole = static_cast<unsigned long long>(value + 0.5);
  return std::to_string(whole) + " " + units[unit];
}
}  // namespace

std::string drive_id(const std::string &drive) {
  if (drive == "/") return "disk_root";
  std::string name;
  for (const char c : drive) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (!name.empty() && name.back() != '_') {
      name += '_';
    }
  }
  while (!name.empty() && name.back() == '_') name.pop_back();
  return name.empty() ? std::string() : "disk_" + name;
}

std::string drive_argument(const std::string &drive) {
  // `C:` rather than `C:\`: a trailing backslash is an escape on an alias
  // line, and check_drivesize takes the letter either way.
  if (drive_letter(drive)) return drive.substr(0, 2);
  if (drive.empty() || drive[0] != '/') return std::string();
  for (const char c : drive) {
    if (std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'' || c == '\\') return std::string();
  }
  return drive;
}

std::vector<check> for_volumes(const std::vector<storage_facts::volume> &volumes) {
  std::vector<check> out;
  std::set<std::string> taken;
  for (const storage_facts::volume &v : volumes) {
    std::string tier, kind;
    if (v.type == "fixed") {
      tier = "recommended";
      kind = "Fixed";
    } else if (v.type == "removable") {
      tier = "optional";
      kind = "Removable";
    } else if (v.type == "remote") {
      tier = "optional";
      kind = "Remote";
    } else {
      continue;
    }
    const std::string argument = drive_argument(v.id);
    const std::string id = drive_id(v.id);
    if (argument.empty() || id.empty() || !taken.insert(id).second) continue;
    check c;
    c.id = id;
    c.command = "check_drivesize";
    c.arguments = "drive=" + argument;
    c.tier = tier;
    c.interval = "5m";
    std::string what;
    if (!v.filesystem.empty()) what = v.filesystem;
    if (v.size_bytes > 0) what += (what.empty() ? "" : ", ") + size_text(v.size_bytes);
    c.why = kind + " volume " + argument + (what.empty() ? "" : " (" + what + ")") + ": free space.";
    if (v.type == "remote") c.why += " Optional: the check waits on the server the volume is on.";
    if (v.type == "removable") c.why += " Optional: the volume may not be there.";
    out.push_back(c);
  }
  return out;
}

}  // namespace suggest_checks
