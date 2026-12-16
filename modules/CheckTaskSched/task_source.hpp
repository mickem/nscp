// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// Where check_tasksched's records come from, per platform:
// task_source_win.cpp (Task Scheduler, COM) and task_source_linux.cpp
// (systemd timers). The command and its filter are shared.

#include <boost/program_options.hpp>
#include <functional>
#include <memory>
#include <string>

#include "filter.hpp"

namespace task_source {

// The check's source options. Each platform registers the ones it reads.
struct options {
  std::string computer, user, domain, password;  // Windows: remote Task Scheduler
  std::string folder;
  bool recursive = true;
  bool hidden = false;  // Windows: hidden tasks; Linux: transient timers
  bool old = false;     // Windows: the legacy ITask API
};

using visitor = std::function<void(const std::shared_ptr<tasksched_filter::filter_obj> &)>;

void add_options(boost::program_options::options_description &desc, options &opts);

// Every record the options select. Throws nsclient::nsclient_exception when
// the source cannot be read: an unreadable source is never an empty one.
void visit(const options &opts, const visitor &consume);

// The perfdata the check emits by default: the keywords that mean something
// here.
std::string default_perf_config();

// The default warning, and the detail line that explains it. Windows: a
// non-zero LastTaskResult. Linux also warns on a failed service, which can
// fail with exit status 0 (an ExecStartPre= that failed, a start limit hit).
std::string default_warning();
std::string default_detail_syntax();

}  // namespace task_source
