// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "docker_diagnostics.hpp"

#include <algorithm>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/json.hpp>
#include <ctime>
#include <nscapi/macros.hpp>
#include <stdexcept>
#include <str/rfc3339.hpp>
#include <str/utf8.hpp>
#include <threads/guarded_thread.hpp>
#include <utility>

#include "docker_client.hpp"

namespace json = boost::json;

namespace docker_diagnostics {

namespace {

const char *const PATH_CONTAINERS = "/containers/json?all=true";

json::value parse_body(const std::string &body, const std::string &path) {
  try {
    return json::parse(body);
  } catch (const std::exception &e) {
    throw std::runtime_error("Failed to parse docker daemon response from " + path + ": " + utf8::utf8_from_native(e.what()));
  }
}

// An RFC 3339 timestamp as seconds since the epoch; 0 when absent, unparsable
// or the daemon's zero value ("0001-01-01T00:00:00Z", a container that never
// started, which the parser rejects as out of range).
std::int64_t epoch_of(const std::string &rfc3339) {
  const boost::optional<boost::posix_time::ptime> t = str::parse_rfc3339(rfc3339);
  if (!t) return 0;
  const boost::posix_time::ptime epoch(boost::gregorian::date(1970, 1, 1));
  const std::int64_t seconds = (t.value() - epoch).total_seconds();
  return seconds > 0 ? seconds : 0;
}

// What the listing alone says about how much a container wants inspecting:
// the ones that are not running first, otherwise in the daemon's own order
// (a stable sort keeps it). Used to pick which containers are inspected when
// there are more than max_inspected.
bool listing_trouble_first(const container_row &a, const container_row &b) {
  const bool a_running = a.state == "running";
  const bool b_running = b.state == "running";
  return !a_running && b_running;
}

bool trouble_first(const container_row &a, const container_row &b) {
  const int ra = trouble_rank(a);
  const int rb = trouble_rank(b);
  if (ra != rb) return ra < rb;
  if (a.restart_count != b.restart_count) return a.restart_count > b.restart_count;
  if (a.started != b.started) return a.started > b.started;
  return a.name < b.name;
}

}  // namespace

std::vector<container_row> parse_list(const std::string &body) {
  const json::value root = parse_body(body, PATH_CONTAINERS);
  if (!root.is_array()) {
    throw std::runtime_error(std::string("Failed to parse docker daemon response from ") + PATH_CONTAINERS + ": expected a list of containers");
  }
  std::vector<container_row> rows;
  for (const json::value &v : root.as_array()) {
    if (!v.is_object()) continue;
    const json::object &o = v.as_object();
    container_row row;
    row.container_id = docker_checks::get_str(o, "Id");
    // The same helper check_docker reads its `names` keyword from, so a
    // reader can match the row to the check's output byte for byte.
    row.name = docker_checks::container_names(o);
    if (row.name.empty()) row.name = row.container_id;
    if (row.name.empty()) continue;  // not a container the daemon can name
    row.image = docker_checks::get_str(o, "Image");
    row.state = docker_checks::get_str(o, "State");
    row.status = docker_checks::get_str(o, "Status");
    rows.push_back(row);
  }
  return rows;
}

void apply_inspect(container_row &row, const std::string &body) {
  json::value root;
  try {
    root = json::parse(body);
  } catch (const std::exception &) {
    return;
  }
  if (!root.is_object()) return;
  const json::object &o = root.as_object();
  row.inspected = true;
  row.restart_count = docker_checks::get_num(o, "RestartCount");
  if (const json::object *state = docker_checks::get_obj(o, "State")) {
    // The inspect's Status is the listing's State by another name; prefer it,
    // it is the fresher of the two.
    const std::string status = docker_checks::get_str(*state, "Status");
    if (!status.empty()) row.state = status;
    row.exit_code = docker_checks::get_num(*state, "ExitCode");
    row.oom_killed = docker_checks::get_bool(*state, "OOMKilled");
    row.started = epoch_of(docker_checks::get_str(*state, "StartedAt"));
  }
}

int trouble_rank(const container_row &row) {
  if (row.inspected && row.oom_killed) return 0;
  if (row.state == "restarting" || row.state == "dead") return 1;
  if (row.inspected && row.state == "exited" && row.exit_code != 0) return 2;
  if (row.inspected && row.restart_count > 0) return 3;
  if (row.state != "running") return 4;
  return 5;
}

sample make_sample(std::vector<container_row> rows, const std::int64_t now, const std::size_t keep) {
  sample out;
  out.captured_at = now;
  std::stable_sort(rows.begin(), rows.end(), &trouble_first);
  if (rows.size() > keep) {
    rows.resize(keep);
    out.truncated = true;
  }
  out.rows = std::move(rows);
  return out;
}

sample failed_sample(const std::string &error, const std::int64_t now) {
  sample out;
  out.captured_at = now;
  out.error = error;
  return out;
}

sample gather(const docker_checks::fetcher &fetch, const std::string &endpoint, const std::int64_t now) {
  std::string listing;
  try {
    listing = fetch(PATH_CONTAINERS);
  } catch (const docker_checks::docker_http_error &e) {
    throw std::runtime_error("docker daemon at '" + endpoint + "' returned HTTP " + std::to_string(e.status()) + " for " + PATH_CONTAINERS + ": " + e.what());
  } catch (const std::exception &e) {
    throw std::runtime_error("Failed to connect to docker daemon at '" + endpoint + "': " + utf8::utf8_from_native(e.what()));
  }
  std::vector<container_row> rows = parse_list(listing);

  // The listing says which containers are not running; those are inspected
  // first, so that when there are more containers than inspects the ones a
  // reader cares about are the ones with their exit details filled in.
  std::stable_sort(rows.begin(), rows.end(), &listing_trouble_first);
  std::vector<container_row> kept;
  kept.reserve(rows.size());
  std::size_t inspected = 0;
  for (container_row &row : rows) {
    if (inspected < max_inspected && !row.container_id.empty()) {
      const std::string path = std::string(docker_checks::API) + "/containers/" + row.container_id + "/json";
      try {
        apply_inspect(row, fetch(path));
        ++inspected;
      } catch (const docker_checks::docker_http_error &e) {
        // Removed between the listing and now (a --rm job finishing, compose
        // churn): gone is gone, not an error.
        if (e.status() == 404) continue;
        throw std::runtime_error("docker daemon at '" + endpoint + "' returned HTTP " + std::to_string(e.status()) + " for " + path + ": " + e.what());
      } catch (const std::exception &e) {
        throw std::runtime_error("Failed to connect to docker daemon at '" + endpoint + "': " + utf8::utf8_from_native(e.what()));
      }
    }
    kept.push_back(std::move(row));
  }
  return make_sample(std::move(kept), now);
}

void add_section(PB::Diagnostics::DiagnosticsMessage *out, const sample &s) {
  using nscapi::diagnostics::type_bool;
  using nscapi::diagnostics::type_int;
  using nscapi::diagnostics::type_string;
  using nscapi::diagnostics::type_timestamp;
  if (s.captured_at == 0) return;
  auto t = nscapi::diagnostics::table(out, section_containers)
               .describe(
                   "The containers on this host, the ones in trouble first: killed for memory, restarting or dead, exited with an error, restarted, stopped, "
                   "then running")
               .captured_at(s.captured_at);
  t.column("name", type_string, "", "The container's names, as check_docker reports them")
      .column("image")
      .column("state", type_string, "", "created, restarting, running, removing, paused, exited or dead")
      .column("status", type_string, "", "The daemon's own status line, with the exit code and how long ago")
      .column("restart_count", type_int, "", "How often the daemon has restarted the container; null when it was not inspected")
      .column("exit_code", type_int, "", "How the container last exited (0 while running fine); null when it was not inspected")
      .column("oom_killed", type_bool, "", "Whether the last exit was an out-of-memory kill; null when it was not inspected")
      .column("started", type_timestamp, "", "When the container last started; null when it never did");
  if (!s.error.empty()) {
    t.error(s.error);
    return;
  }
  if (s.truncated) t.truncated();
  for (const container_row &r : s.rows) {
    auto row = t.row();
    row.add(r.name).add(r.image).add(r.state).add(r.status);
    if (r.inspected) {
      row.add(r.restart_count).add(r.exit_code).add(r.oom_killed);
    } else {
      row.add_null().add_null().add_null();
    }
    if (r.started > 0)
      row.add_time(r.started);
    else
      row.add_null();
  }
}

// ---------------------------------------------------------------------------

collector::collector(docker_checks::fetcher fetch, std::string endpoint, const std::chrono::seconds interval)
    : fetch_(std::move(fetch)), endpoint_(std::move(endpoint)), interval_(interval) {}

collector::~collector() { stop(); }

void collector::seed(const sample &s) {
  const std::lock_guard<std::mutex> guard(mutex_);
  sample_ = s;
}

void collector::start() {
  std::string error;
  if (!stop_signal_.create(error)) {
    // Without it a stop waits out the current sleep; the thread still runs.
    NSC_LOG_ERROR("Failed to create the docker diagnostics reader's stop signal, stopping it may take up to " + std::to_string(interval_.count()) +
                  "s: " + error);
  }
  thread_ = threads::start_guarded_thread("checkdocker diagnostics", [this]() { this->thread_proc(); }, NSC_THREAD_REPORTER);
}

void collector::stop() {
  stop_requested_ = true;
  stop_signal_.signal();
  if (thread_) {
    thread_->join();
    thread_.reset();
  }
  stop_signal_.close();
}

sample collector::get() const {
  const std::lock_guard<std::mutex> guard(mutex_);
  return sample_;
}

void collector::refresh() {
  const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
  sample fresh;
  try {
    fresh = gather(fetch_, endpoint_, now);
  } catch (const std::exception &e) {
    // The section carries the reason instead of a healthy-looking empty
    // table; the previous rows are not kept, since a daemon that cannot be
    // read says nothing about what runs now.
    fresh = failed_sample(utf8::utf8_from_native(e.what()), now);
  }
  const std::lock_guard<std::mutex> guard(mutex_);
  sample_ = std::move(fresh);
}

void collector::thread_proc() {
  // The first refresh is now: a table that says nothing for an interval after
  // the module loaded is a table that misses the failure right after it.
  while (!stop_requested_) {
    refresh();
    if (stop_requested_) break;
    const threads::stop_signal::wait_result waited = stop_signal_.wait_for(std::chrono::duration_cast<std::chrono::milliseconds>(interval_));
    if (waited == threads::stop_signal::wait_result::signalled) break;
    if (waited == threads::stop_signal::wait_result::failed) {
      // No usable stop signal: sleep in short steps so a stop is noticed.
      for (std::chrono::seconds slept(0); slept < interval_ && !stop_requested_; slept += std::chrono::seconds(1)) {
        boost::this_thread::sleep_for(boost::chrono::seconds(1));
      }
    }
  }
}

}  // namespace docker_diagnostics
