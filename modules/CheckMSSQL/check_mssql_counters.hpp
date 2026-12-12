// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <map>
#include <nscapi/protobuf/command.hpp>
#include <string>
#include <vector>

#include "odbc_query.hpp"

namespace check_mssql_counters_command {

// Raw counter row: the second snapshot of sys.dm_os_performance_counters
// joined with the first (prev_value), plus the measured sampling window.
struct counter_row {
  std::string name;
  long long value = 0;
  bool has_prev = false;
  long long prev_value = 0;
  long long elapsed_ms = 0;
};

// The engine counters as exposed to the filter engine (one row per instance).
// All rates are per second over the sampling window; -1 = counter unavailable
// (latch_wait_ms, the newest, is an optional instead).
struct counters_info {
  double hit_ratio = -1;             // buffer cache hit ratio, percent
  long long page_life_expectancy = -1;  // seconds
  double batch_requests = -1;
  double compilations = -1;
  double recompilations = -1;
  double lazy_writes = -1;
  double deadlocks = -1;
  double lock_waits = -1;
  // Average wait per waiting latch request over the window, in whole
  // milliseconds. Disengaged when it cannot be computed: there is then no
  // number to compare, and a sentinel such as -1 would sail under every
  // `latch_wait_ms > N` threshold.
  boost::optional<long long> latch_wait_ms;

  double get_hit_ratio() const { return hit_ratio; }
  long long get_page_life_expectancy() const { return page_life_expectancy; }
  double get_batch_requests() const { return batch_requests; }
  double get_compilations() const { return compilations; }
  double get_recompilations() const { return recompilations; }
  double get_lazy_writes() const { return lazy_writes; }
  double get_deadlocks() const { return deadlocks; }
  double get_lock_waits() const { return lock_waits; }
  boost::optional<long long> get_latch_wait_ms() const { return latch_wait_ms; }

  std::string show() const { return "mssql"; }
};

// Pure: fold the sampled counter rows into the summary object. Per-second
// rates use (value - prev) / elapsed; the hit ratio prefers the delta of
// value/base over the sampling window (the lifetime ratio converges to ~100%
// and hides regressions) and falls back to the lifetime ratio when the base
// did not move. The average latch wait is the same kind of value/base pair
// but has no lifetime fallback: no waits in the window is 0, and it has no
// value at all, rather than -1, when a counter or a snapshot is missing.
counters_info build_counters(const std::vector<counter_row> &rows);

// One read of the same counters, for a caller that keeps the previous read
// itself (the metrics sampler, mssql_metrics.hpp): counter name -> raw
// cntr_value. No WAITFOR - the caller's own interval is the sampling window.
typedef std::map<std::string, long long> counter_sample;
counter_sample read_sample(mssql_odbc::session &session);

// Pure: turn two reads `elapsed_ms` apart into the rows build_counters()
// takes. `previous` is null for the first read, and a counter the previous
// read did not hold has no previous value either: its rate is then
// unavailable rather than computed against 0.
std::vector<counter_row> join_samples(const counter_sample *previous, const counter_sample &current, long long elapsed_ms);

void check(const mssql_odbc::connection_info &defaults, const PB::Commands::QueryRequestMessage::Request &request,
           PB::Commands::QueryResponseMessage::Response *response);

}  // namespace check_mssql_counters_command
