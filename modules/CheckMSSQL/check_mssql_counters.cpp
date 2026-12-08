// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_mssql_counters.hpp"

#include <check/duration_keyword.hpp>
#include <cmath>
#include <memory>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>

#include "mssql_options.hpp"
#include "mssql_sampling.hpp"

namespace check_mssql_counters_command {

namespace {

// Which counters to read, written once and interpolated into both snapshots
// below. They have to select exactly the same set: if the two predicates ever
// drifted apart, the second read would find no matching first-read row,
// prev_value would stay NULL and that counter would report the -1 "unavailable"
// sentinel forever - no error, just a plausible wrong value.
//
// object_name carries the instance prefix (SQLServer: or MSSQL$<instance>:) and
// the columns are nchar-padded, hence the RTRIM + LIKE '%:...' matching. Locks
// counters exist per lock type; only the _Total instance is wanted. The
// Latches object has no instances, and its counter names are distinct from
// every other name selected here, which the @c1 primary key relies on.
const std::string COUNTER_PREDICATE =
    "(RTRIM(pc.object_name) LIKE '%:Buffer Manager' AND RTRIM(pc.counter_name) IN"
    " ('Buffer cache hit ratio', 'Buffer cache hit ratio base', 'Page life expectancy', 'Lazy writes/sec'))"
    " OR (RTRIM(pc.object_name) LIKE '%:SQL Statistics' AND RTRIM(pc.counter_name) IN"
    " ('Batch Requests/sec', 'SQL Compilations/sec', 'SQL Re-Compilations/sec'))"
    " OR (RTRIM(pc.object_name) LIKE '%:Locks' AND RTRIM(pc.instance_name) = '_Total' AND RTRIM(pc.counter_name) IN"
    " ('Number of Deadlocks/sec', 'Lock Waits/sec'))"
    " OR (RTRIM(pc.object_name) LIKE '%:Latches' AND RTRIM(pc.counter_name) IN"
    " ('Average Latch Wait Time (ms)', 'Average Latch Wait Time Base'))";

// Most of these counters are cumulative since instance start, so a single read
// is meaningless as a rate. Two snapshots bracket a WAITFOR DELAY sampling
// window (kept server-side so client latency does not stretch it), and the
// window is measured rather than assumed.
const std::string COUNTERS_SQL = mssql_sampling::batch(
    " DECLARE @c1 TABLE(counter_name nvarchar(128) PRIMARY KEY, cntr_value bigint);"
    " INSERT INTO @c1 SELECT RTRIM(pc.counter_name), pc.cntr_value FROM sys.dm_os_performance_counters pc"
    " WHERE " +
        COUNTER_PREDICATE,
    " SELECT RTRIM(pc.counter_name) AS counter_name, pc.cntr_value AS value, c1.cntr_value AS prev_value,"
    " @elapsed_ms AS elapsed_ms"
    " FROM sys.dm_os_performance_counters pc"
    " LEFT JOIN @c1 c1 ON c1.counter_name = RTRIM(pc.counter_name)"
    " WHERE " +
        COUNTER_PREDICATE);

// The single read the metrics sampler takes every interval: the same counters,
// from the same predicate, without the server-side wait.
const std::string SAMPLE_SQL =
    "SET NOCOUNT ON; SELECT RTRIM(pc.counter_name) AS counter_name, pc.cntr_value AS value FROM sys.dm_os_performance_counters pc WHERE " +
    COUNTER_PREDICATE;

typedef counters_info filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj>> native_context;
struct filter_obj_handler : native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

filter_obj_handler::filter_obj_handler() {
  registry_.add_float("hit_ratio", &filter_obj::get_hit_ratio, "Buffer cache hit ratio in percent over the sampling window (-1 if unavailable)")
      .add_float_perf("%", "", "_hit_ratio")
      .add_float("batch_requests", &filter_obj::get_batch_requests, "Batch requests per second (-1 if unavailable)")
      .add_float_perf("", "", "_batch_requests")
      .add_float("compilations", &filter_obj::get_compilations, "SQL compilations per second (-1 if unavailable)")
      .add_float_perf("", "", "_compilations")
      .add_float("recompilations", &filter_obj::get_recompilations, "SQL re-compilations per second (-1 if unavailable)")
      .add_float_perf("", "", "_recompilations")
      .add_float("lazy_writes", &filter_obj::get_lazy_writes, "Lazy writer pages flushed per second, sustained values mean memory pressure (-1 if unavailable)")
      .add_float_perf("", "", "_lazy_writes")
      .add_float("deadlocks", &filter_obj::get_deadlocks, "Deadlocks per second across all lock types (-1 if unavailable)")
      .add_float_perf("", "", "_deadlocks")
      .add_float("lock_waits", &filter_obj::get_lock_waits, "Lock requests per second that had to wait (-1 if unavailable)")
      .add_float_perf("", "", "_lock_waits");
  // latch_wait_ms has no value when a latch counter or a snapshot is missing,
  // or the counters were reset inside the window: it renders as 'unknown',
  // compares false against every number and emits no perfdata.
  registry_
      .add_optional_int_var("latch_wait_ms", duration_keyword::type_milliseconds, [](auto obj) { return obj->get_latch_wait_ms(); }, "unknown",
                            "Average time in whole milliseconds a latch request that had to wait spent waiting, over the sampling window; 0 when no "
                            "latch request waited. 'unknown' when the counters are unavailable; every numeric comparison is then false, so test "
                            "`latch_wait_ms = 'unknown'` for it")
      .add_int_perf("ms", "", "_latch_wait_ms");
  registry_.add_converter(duration_keyword::type_milliseconds, &duration_keyword::parse_duration_ms<std::shared_ptr<filter_obj>>);
  registry_
      .add_int_var("page_life_expectancy", &filter_obj::get_page_life_expectancy,
                   "Seconds a page stays in the buffer pool without being referenced (-1 if unavailable)")
      .add_int_perf("s", "", "_page_life_expectancy");
}

}  // namespace

counters_info build_counters(const std::vector<counter_row> &rows) {
  using mssql_sampling::rate;
  counters_info info;
  long long hit_value = -1, hit_base = -1, hit_value_prev = -1, hit_base_prev = -1;
  bool has_hit_prev = false, has_base_prev = false;
  long long latch_value = -1, latch_base = -1, latch_value_prev = -1, latch_base_prev = -1;
  bool has_latch_prev = false, has_latch_base_prev = false;
  for (const counter_row &row : rows) {
    if (row.name == "Buffer cache hit ratio") {
      hit_value = row.value;
      has_hit_prev = row.has_prev;
      hit_value_prev = row.prev_value;
    } else if (row.name == "Buffer cache hit ratio base") {
      hit_base = row.value;
      has_base_prev = row.has_prev;
      hit_base_prev = row.prev_value;
    } else if (row.name == "Average Latch Wait Time (ms)") {
      latch_value = row.value;
      has_latch_prev = row.has_prev;
      latch_value_prev = row.prev_value;
    } else if (row.name == "Average Latch Wait Time Base") {
      latch_base = row.value;
      has_latch_base_prev = row.has_prev;
      latch_base_prev = row.prev_value;
    } else if (row.name == "Page life expectancy") {
      info.page_life_expectancy = row.value;
    } else if (row.name == "Batch Requests/sec") {
      info.batch_requests = rate(row.value, row.has_prev, row.prev_value, row.elapsed_ms);
    } else if (row.name == "SQL Compilations/sec") {
      info.compilations = rate(row.value, row.has_prev, row.prev_value, row.elapsed_ms);
    } else if (row.name == "SQL Re-Compilations/sec") {
      info.recompilations = rate(row.value, row.has_prev, row.prev_value, row.elapsed_ms);
    } else if (row.name == "Lazy writes/sec") {
      info.lazy_writes = rate(row.value, row.has_prev, row.prev_value, row.elapsed_ms);
    } else if (row.name == "Number of Deadlocks/sec") {
      info.deadlocks = rate(row.value, row.has_prev, row.prev_value, row.elapsed_ms);
    } else if (row.name == "Lock Waits/sec") {
      info.lock_waits = rate(row.value, row.has_prev, row.prev_value, row.elapsed_ms);
    }
  }
  const bool hit_reset = has_hit_prev && mssql_sampling::delta(hit_value, hit_value_prev) < 0;
  const bool base_reset = has_base_prev && mssql_sampling::delta(hit_base, hit_base_prev) < 0;
  if (hit_value >= 0 && hit_base > 0 && !hit_reset && !base_reset) {
    if (has_hit_prev && has_base_prev && hit_base - hit_base_prev > 0) {
      // Ratio over the sampling window: the lifetime ratio converges to ~100%
      // on a long-running instance and hides a cold or thrashing cache.
      info.hit_ratio = 100.0 * static_cast<double>(hit_value - hit_value_prev) / static_cast<double>(hit_base - hit_base_prev);
    } else {
      // Nothing touched the cache during the window: fall back to lifetime.
      info.hit_ratio = 100.0 * static_cast<double>(hit_value) / static_cast<double>(hit_base);
    }
  }
  // "Average Latch Wait Time (ms)" is the cumulative milliseconds waited and
  // its base the cumulative number of latch requests that waited, so the
  // average is the one delta over the other. There is no lifetime fallback as
  // for the hit ratio: a window in which nothing waited is a real 0, and the
  // average since instance start would report an old incident for ever. And
  // there is no -1: without both counters in both snapshots it has no value.
  if (latch_value >= 0 && latch_base >= 0 && has_latch_prev && has_latch_base_prev) {
    const long long waited_ms = mssql_sampling::delta(latch_value, latch_value_prev);
    const long long waits = mssql_sampling::delta(latch_base, latch_base_prev);
    if (waited_ms >= 0 && waits > 0) {
      info.latch_wait_ms = std::llround(static_cast<double>(waited_ms) / static_cast<double>(waits));
    } else if (waited_ms >= 0 && waits == 0) {
      info.latch_wait_ms = 0LL;
    }
  }
  return info;
}

counter_sample read_sample(mssql_odbc::session &session) {
  const mssql_odbc::result res = session.execute(SAMPLE_SQL);
  counter_sample sample;
  for (std::size_t i = 0; i < res.rows.size(); i++) {
    sample[res.get_string(i, "counter_name")] = res.get_int(i, "value");
  }
  return sample;
}

std::vector<counter_row> join_samples(const counter_sample *previous, const counter_sample &current, const long long elapsed_ms) {
  std::vector<counter_row> rows;
  rows.reserve(current.size());
  for (const counter_sample::value_type &entry : current) {
    counter_row row;
    row.name = entry.first;
    row.value = entry.second;
    row.elapsed_ms = elapsed_ms;
    if (previous != nullptr) {
      const counter_sample::const_iterator before = previous->find(entry.first);
      if (before != previous->end()) {
        row.has_prev = true;
        row.prev_value = before->second;
      }
    }
    rows.push_back(row);
  }
  return rows;
}

void check(const mssql_odbc::connection_info &defaults, const PB::Commands::QueryRequestMessage::Request &request,
           PB::Commands::QueryResponseMessage::Response *response) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  mssql_odbc::connection_info info = defaults;

  filter_type filter;
  // No default thresholds: healthy values are hardware- and workload-specific
  // (PLE scales with buffer pool size, batch rates with load).
  filter_helper.add_options("", "", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${list}",
                           "hit ratio ${hit_ratio}%, PLE ${page_life_expectancy}s, ${batch_requests} batches/s, ${compilations} compilations/s, "
                           "${lazy_writes} lazy writes/s, ${lock_waits} lock waits/s, ${deadlocks} deadlocks/s",
                           "mssql", "%(status): No performance counters found", "");
  // A counters check is only useful if it graphs: emit every counter as
  // perfdata even when no threshold references it.
  filter_helper.set_default_perf_config("extra(hit_ratio;page_life_expectancy;batch_requests;compilations;recompilations;lazy_writes;deadlocks;lock_waits)");
  mssql_options::add_connection_options(filter_helper.get_desc(), info);

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;

  mssql_options::with_session(info, response, [&](mssql_odbc::session &session) {
    const mssql_odbc::result res = session.execute(COUNTERS_SQL);
    std::vector<counter_row> rows;
    for (std::size_t i = 0; i < res.rows.size(); i++) {
      counter_row row;
      row.name = res.get_string(i, "counter_name");
      row.value = res.get_int(i, "value");
      row.has_prev = !res.is_null(i, "prev_value");
      if (row.has_prev) row.prev_value = res.get_int(i, "prev_value");
      row.elapsed_ms = res.get_int(i, "elapsed_ms");
      rows.push_back(row);
    }

    if (!rows.empty()) {
      auto record = std::make_shared<filter_obj>(build_counters(rows));
      filter.match(record);
    }
    filter_helper.post_process(filter);
  });
}

}  // namespace check_mssql_counters_command
