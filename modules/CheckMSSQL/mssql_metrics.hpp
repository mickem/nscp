// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <chrono>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <set>
#include <string>

#include "check_mssql_counters.hpp"

// The `mssql` metrics: the engine counters check_mssql_counters reports, for
// the configured server, published from a background sample rather than a
// check run.
//
// One read of sys.dm_os_performance_counters per `metrics interval` (on the
// sampler's thread, mssql_metrics_refresher.hpp, never on the core's metrics
// thread) is joined with the read before it, so a rate is the average over
// the interval between the two. publish() turns the last good result into a
// bundle; it is what fetchMetrics calls.
//
// Keys are the wire format (/api/v2/metrics, the web UI, Graphite, ...), so
// they are chosen once, and named after the check's keywords:
//
//   mssql.up                            1 when the last sample succeeded
//   mssql.last_success_age              seconds since the last sample that did
//   mssql.counters.hit_ratio            percent
//   mssql.counters.page_life_expectancy seconds
//   mssql.counters.batch_requests       per second, as are compilations,
//                                       recompilations, lazy_writes, deadlocks
//                                       and lock_waits
//   mssql.counters.latch_wait           milliseconds
//
// Every value is a gauge: the rates are per second over the interval, not
// SQL Server's cumulative totals, which restart from 0 with the instance.
namespace mssql_metrics {

// Joins each read with the one before it. Used from one thread only.
class sampler {
 public:
  // The counters as of `current`, read at `at`. The first call has nothing
  // to compare with: it yields the page life expectancy and the lifetime hit
  // ratio, and no rates.
  check_mssql_counters_command::counters_info next(const check_mssql_counters_command::counter_sample &current, std::chrono::steady_clock::time_point at);

 private:
  bool has_previous_ = false;
  check_mssql_counters_command::counter_sample previous_;
  std::chrono::steady_clock::time_point previous_at_;
};

// What fetchMetrics knows when it publishes.
struct publication {
  // The counters to publish, or null to publish none (no sample has
  // succeeded, or the last success is too old to stand for the server now).
  const check_mssql_counters_command::counters_info *data = nullptr;
  // Whether the most recent sample succeeded and is recent enough to stand
  // for the server now (see mssql_metrics_refresher::publication_of).
  bool up = false;
  // Publish nothing at all: the sampling has only just started.
  bool silent = false;
  // Seconds since the most recent sample that succeeded; negative when none has.
  long long last_success_age = -1;
};

// The sections a summary reduces: none. `counters` describes the server as
// a whole, so it is published in full at summary.
const std::set<std::string> &summarisable_sections();

// Append the `mssql` bundle to `response`, at the levels `levels` sets
// ([/settings/mssql/metrics]); the default publishes everything. A counter
// the server did not report, or a rate with no previous read to compare
// with, gets no series: the check's -1 "unavailable" is never published as a
// value.
void publish(const publication &what, PB::Metrics::MetricsMessage::Response *response,
             const nscapi::metrics_level::policy &levels = nscapi::metrics_level::policy());

}  // namespace mssql_metrics
