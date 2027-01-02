// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The `docker.containers` diagnostics section ([/settings/docker/diagnostics]
// containers): every container the daemon knows, the ones in trouble first.
//
// A failed check on a container host - a check_docker that found a container
// down, a check_cpu or check_memory that went red because a container is
// looping - is explained by what the containers were doing at the time: which
// one was restarting, which one the kernel killed for its memory, what the
// last one to exit said. That is this table. A row is a container's names,
// image, state, the daemon's own status line ("Up 3 hours (healthy)", "Exited
// (137) 2 minutes ago"), how often it has been restarted, how it last exited,
// whether that exit was an out-of-memory kill, and when it last started.
//
// Never a command line, an environment or a mount: those carry credentials.
//
// The daemon is read on a thread of this module's own (collector), every
// `containers interval`, never from fetchDiagnostics, which copies the last
// refresh. A refresh is one listing (GET /containers/json?all=true) plus one
// inspect per container (GET /containers/<id>/json) for the restart count and
// the exit details, which the listing does not carry; the containers that
// look troubled from the listing alone are inspected first and at most
// max_inspected are inspected at all, so a host running hundreds of
// containers costs a bounded number of requests per refresh.
//
// Everything here is platform neutral and unit tested against canned daemon
// payloads through the same injected fetcher the checks use.

#include <atomic>
#include <boost/thread/thread.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <nscapi/nscapi_diagnostics_helper.hpp>
#include <string>
#include <threads/stop_signal.hpp>
#include <vector>

#include "check_docker.hpp"

namespace docker_diagnostics {

static constexpr const char *section_containers = "docker.containers";

// How often the collector re-reads the daemon while the section is on, and
// the least an operator may ask for.
static constexpr int default_interval_seconds = 30;
static constexpr int min_interval_seconds = 10;
static constexpr int max_interval_seconds = 24 * 3600;

// The most containers one refresh inspects. The rest are listed with what the
// listing says about them and null for what only an inspect would have told.
static constexpr std::size_t max_inspected = 100;

// One row of the table.
struct container_row {
  // The daemon's Id: what the inspect is addressed to, not shown.
  std::string container_id;
  // The container's names, comma separated: the `names` keyword of
  // check_docker for the same container.
  std::string name;
  std::string image;
  // The listing's State: created, restarting, running, removing, paused,
  // exited or dead.
  std::string state;
  // The listing's Status, the daemon's own words: "Up 3 hours (healthy)",
  // "Exited (137) 2 minutes ago".
  std::string status;
  // Set once the inspect has been read; the four below are null until then.
  bool inspected = false;
  std::int64_t restart_count = 0;
  std::int64_t exit_code = 0;
  bool oom_killed = false;
  // When the container last started, seconds since the epoch; 0 when it never
  // did or it is not known.
  std::int64_t started = 0;
};

struct sample {
  // 0 until the first refresh.
  std::int64_t captured_at = 0;
  std::vector<container_row> rows;
  // More containers than rows were kept.
  bool truncated = false;
  // Set when the daemon could not be read: the section then says so rather
  // than reporting a host without containers.
  std::string error;
};

// The listing, one row per container, with what GET /containers/json?all=true
// says. Throws std::runtime_error naming the path for a payload of the wrong
// shape.
std::vector<container_row> parse_list(const std::string &body);

// Fill in what GET /containers/<id>/json adds: RestartCount and the State's
// ExitCode, OOMKilled and StartedAt. Tolerant of fields the daemon leaves
// out, like the checks; a payload that is not an object leaves the row as it
// was (and not inspected).
void apply_inspect(container_row &row, const std::string &body);

// How badly a row wants reading: 0 for an out-of-memory kill, then a
// container restarting or dead, then one that exited with an error, then one
// that has been restarted, then one that is not running, then the running
// ones. What the core's row cap keeps is the front of the table, so this is
// what decides what a reader sees.
int trouble_rank(const container_row &row);

// Order the rows for the table and keep at most `keep`: the troubled first
// (trouble_rank), then by restart count, then the most recently started, then
// by name.
sample make_sample(std::vector<container_row> rows, std::int64_t now, std::size_t keep = nscapi::diagnostics::max_rows);

// A refresh that failed: the section reports the error from now on.
sample failed_sample(const std::string &error, std::int64_t now);

// One refresh: list, inspect (the troubled first, at most max_inspected),
// rank and cap. A container removed between the listing and its inspect is
// dropped. Throws std::runtime_error when the daemon cannot be read or
// answers the listing with something other than a list of containers.
sample gather(const docker_checks::fetcher &fetch, const std::string &endpoint, std::int64_t now);

// The section from the last refresh; nothing before the first one.
void add_section(PB::Diagnostics::DiagnosticsMessage *out, const sample &s);

// The thread that refreshes the sample every `interval`, and the sample it
// holds. Started by the module when the section is on, stopped and replaced
// on every load; fetchDiagnostics copies get().
class collector {
 public:
  collector(docker_checks::fetcher fetch, std::string endpoint, std::chrono::seconds interval);
  ~collector();
  collector(const collector &) = delete;
  collector &operator=(const collector &) = delete;

  // Carry the previous collector's sample over a reload, so the table does
  // not go blank until the first refresh.
  void seed(const sample &s);

  void start();
  void stop();

  // Cheap: copies what the thread last read.
  sample get() const;

 private:
  void thread_proc();
  void refresh();

  const docker_checks::fetcher fetch_;
  const std::string endpoint_;
  const std::chrono::seconds interval_;

  mutable std::mutex mutex_;
  sample sample_;

  std::shared_ptr<boost::thread> thread_;
  threads::stop_signal stop_signal_;
  std::atomic<bool> stop_requested_{false};
};

}  // namespace docker_diagnostics
