// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The macOS growth spots: the temp directories (including /private/var/folders,
// where every account's TMPDIR and caches live), the log directories and the
// swap files dynamic_pager keeps beside the prefix vm.swapfileprefix names.
// There is no shadow-copy storage to report.

#include <dirent.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <str/utf8.hpp>
#include <string>
#include <vector>

#include "growth_spots.hpp"

namespace growth_spots {

namespace {

spot make(const std::string &path, const char *kind, const spot::type_t type) {
  spot s;
  s.path = path;
  s.kind = kind;
  s.type = type;
  return s;
}

// The path every swap file's name starts with: /private/var/vm/swapfile gives
// swapfile0, swapfile1, ... in /private/var/vm.
std::string swap_file_prefix() {
  char buffer[1024];
  std::size_t size = sizeof(buffer);
  if (sysctlbyname("vm.swapfileprefix", buffer, &size, nullptr, 0) != 0 || size == 0) return "/private/var/vm/swapfile";
  return std::string(buffer, strnlen(buffer, size));
}

std::vector<std::string> swap_files() {
  std::vector<std::string> files;
  const std::string prefix = swap_file_prefix();
  const std::string::size_type slash = prefix.rfind('/');
  if (slash == std::string::npos || slash == 0) return files;
  const std::string folder = prefix.substr(0, slash);
  const std::string stem = prefix.substr(slash + 1);
  DIR *dir = opendir(folder.c_str());
  if (dir == nullptr) return files;
  while (const struct dirent *entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (!stem.empty() && name.compare(0, stem.size(), stem) == 0) files.push_back(folder + "/" + name);
  }
  closedir(dir);
  std::sort(files.begin(), files.end());
  return files;
}

}  // namespace

std::vector<spot> discover(const std::string &agent_log_dir) {
  std::vector<spot> out;
  const char *tmpdir = std::getenv("TMPDIR");
  if (tmpdir != nullptr && tmpdir[0] == '/') out.push_back(make(tmpdir, kind_temp, spot::directory));
  // /tmp, /var and /etc are links into /private; the walk does not follow
  // links, so name where they lead.
  out.push_back(make("/private/tmp", kind_temp, spot::directory));
  out.push_back(make("/private/var/tmp", kind_temp, spot::directory));
  out.push_back(make("/private/var/folders", kind_temp, spot::directory));
  if (!agent_log_dir.empty()) out.push_back(make(agent_log_dir, kind_logs, spot::directory));
  out.push_back(make("/private/var/log", kind_logs, spot::directory));
  out.push_back(make("/Library/Logs", kind_logs, spot::directory));
  for (const std::string &p : swap_files()) out.push_back(make(p, kind_swap_file, spot::file));
  return out;
}

bool file_size(const std::string &path, unsigned long long &size, std::string &error) {
  struct stat st;
  if (stat(path.c_str(), &st) != 0) {
    if (errno == ENOENT || errno == ENOTDIR) return false;
    error = "could not be read: " + utf8::utf8_from_native(std::strerror(errno));
    return true;
  }
  size = static_cast<unsigned long long>(st.st_size);
  return true;
}

void lower_priority() {
  // Throttled disk I/O for this thread: its reads give way to everything that
  // is not itself throttled.
  setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_THREAD, IOPOL_THROTTLE);
  // And the background quality-of-service class, which is the lowest CPU
  // priority a thread can ask for here.
  pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0);
}

// A volume is case-insensitive unless it was formatted otherwise, and the
// system volume says which this host is. Asked rather than assumed; when the
// question cannot be answered the common case is.
bool paths_ignore_case() {
  errno = 0;
  const long sensitive = pathconf("/", _PC_CASE_SENSITIVE);
  if (sensitive == -1) return true;
  return sensitive == 0;
}

}  // namespace growth_spots
