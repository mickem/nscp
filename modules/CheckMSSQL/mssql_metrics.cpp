// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "mssql_metrics.hpp"

#include <nscapi/nscapi_metrics_helper.hpp>

namespace mssql_metrics {

check_mssql_counters_command::counters_info sampler::next(const check_mssql_counters_command::counter_sample &current,
                                                         const std::chrono::steady_clock::time_point at) {
  long long elapsed_ms = 0;
  if (has_previous_) elapsed_ms = static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(at - previous_at_).count());
  const check_mssql_counters_command::counters_info info =
      check_mssql_counters_command::build_counters(check_mssql_counters_command::join_samples(has_previous_ ? &previous_ : nullptr, current, elapsed_ms));
  previous_ = current;
  previous_at_ = at;
  has_previous_ = true;
  return info;
}

namespace {

using nscapi::metrics::describe;
using nscapi::metrics::metric;

void publish_counters(PB::Metrics::MetricsBundle *counters, const check_mssql_counters_command::counters_info &c) {
  describe(counters, "SQL Server engine performance counters (sys.dm_os_performance_counters)");
  if (c.hit_ratio >= 0) {
    metric(counters, "hit_ratio").help("Buffer cache hit ratio over the last metrics interval").unit("percent").gauge(c.hit_ratio);
  }
  if (c.page_life_expectancy >= 0) {
    metric(counters, "page_life_expectancy")
        .help("Seconds a page stays in the buffer pool without being referenced")
        .unit("seconds")
        .gauge(c.page_life_expectancy);
  }
  // Rates: per second over the interval, so no unit (see the metrics rules -
  // a family named ..._seconds or ..._bytes would claim the sample is one).
  if (c.batch_requests >= 0) metric(counters, "batch_requests").help("Batch requests per second").gauge(c.batch_requests);
  if (c.compilations >= 0) metric(counters, "compilations").help("SQL compilations per second").gauge(c.compilations);
  if (c.recompilations >= 0) metric(counters, "recompilations").help("SQL re-compilations per second").gauge(c.recompilations);
  if (c.lazy_writes >= 0) metric(counters, "lazy_writes").help("Pages flushed by the lazy writer per second").gauge(c.lazy_writes);
  if (c.deadlocks >= 0) metric(counters, "deadlocks").help("Deadlocks per second, across all lock types").gauge(c.deadlocks);
  if (c.lock_waits >= 0) metric(counters, "lock_waits").help("Lock requests per second that had to wait").gauge(c.lock_waits);
  if (c.latch_wait_ms) {
    metric(counters, "latch_wait")
        .help("Average time a latch request that had to wait spent waiting, over the last metrics interval")
        .unit("milliseconds")
        .gauge(c.latch_wait_ms.value());
  }
}

}  // namespace

const std::set<std::string> &summarisable_sections() {
  static const std::set<std::string> sections;
  return sections;
}

void publish(const publication &what, PB::Metrics::MetricsMessage::Response *response, const nscapi::metrics_level::policy &levels) {
  if (!levels.publishes_anything()) return;
  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("mssql");
  describe(bundle, "Microsoft SQL Server, read over the configured connection");
  metric(bundle, "up").help("1 when the last read of the engine counters succeeded and is at most three metrics intervals old, else 0").gauge(what.up ? 1 : 0);
  if (what.last_success_age >= 0) {
    metric(bundle, "last_success_age").help("Seconds since the last read of the engine counters that succeeded").unit("seconds").gauge(what.last_success_age);
  }
  if (what.data == nullptr) return;
  PB::Metrics::MetricsBundle *counters = bundle->add_children();
  counters->set_key("counters");
  publish_counters(counters, *what.data);
  nscapi::metrics_level::apply(levels, bundle, summarisable_sections());
}

}  // namespace mssql_metrics
