// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Linux reader for check_oom: the oom_kill line of /proc/vmstat and, when it
// is not 0, the kernel's log through /dev/kmsg.

#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>

#include "check_oom.h"
#include "pressure.h"
#include "procfs_linux.h"

namespace oom_check {

namespace {

// Every record still in the log, one per read(). Opening it is refused to an
// unprivileged process where kernel.dmesg_restrict is set, and a container
// usually has no /dev/kmsg: both mean "no names", not an error.
bool read_log(std::vector<log_kill> &out) {
  const int fd = ::open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return false;
  // The size the kernel formats a record into; a smaller buffer is EINVAL.
  char buffer[8192];
  bool ok = true;
  // The limit only matters if the log is written faster than it is read.
  for (int records = 0; records < 1000000; records++) {
    const ssize_t size = ::read(fd, buffer, sizeof(buffer));
    if (size < 0) {
      // EPIPE: records were overwritten under us, the next read goes on with
      // the oldest left.
      if (errno == EINTR || errno == EPIPE) continue;
      ok = errno == EAGAIN;
      break;
    }
    if (size == 0) break;
    log_kill kill;
    if (parse_kmsg_record(std::string(buffer, static_cast<std::size_t>(size)), kill)) out.push_back(kill);
  }
  ::close(fd);
  return ok;
}

}  // namespace

reading read_oom(const bool with_log) {
  reading out;
  unsigned long long total = 0;
  if (!pressure::parse_vmstat_value(procfs::read_file("/proc/vmstat"), "oom_kill", total)) {
    out.unavailable = "No OOM kill count: /proc/vmstat cannot be read or has no oom_kill (it needs Linux 4.13 or later)";
    return out;
  }
  struct timespec ts{};
  if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    out.unavailable = "Failed to read the monotonic clock";
    return out;
  }
  out.total = static_cast<long long>(total);
  out.now = static_cast<long long>(ts.tv_sec);
  if (with_log && out.total > 0) out.log_readable = read_log(out.log);
  return out;
}

}  // namespace oom_check
