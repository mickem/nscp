// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckDocker.h"

#include <chrono>
#include <ctime>
#include <net/http/client.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <sstream>
#include <str/format.hpp>
#include <str/utf8.hpp>

#include "check_docker_df.hpp"
#include "check_docker_restarts.hpp"
#include "check_docker_stats.hpp"
#include "docker_client.hpp"
#include "docker_diagnostics.hpp"
#include "docker_endpoint.hpp"
#include "docker_facts.hpp"

namespace sh = nscapi::settings_helper;

namespace {
// The real transport: named pipe on Windows, unix domain socket elsewhere
// (both are the "pipe" protocol of the http client). The endpoint has been
// validated by the check before this factory is invoked.
docker_checks::fetcher make_daemon_fetcher(const std::string &endpoint, const int timeout_seconds) {
  return [endpoint, timeout_seconds](const std::string &path) -> std::string {
    // The server argument only feeds the Host header; the daemon does not
    // route on it, but modern daemons reject requests without one ("400 Bad
    // Request"), same as curl's --unix-socket which sends Host: localhost.
    http::request rq("GET", "localhost", path);
    rq.add_default_headers();
    http::http_client_options options("pipe", "", "", "");
    options.timeout_seconds_ = timeout_seconds > 0 ? static_cast<unsigned int>(timeout_seconds) : 10;
    http::simple_client client(options);
    // fetch(), not execute(): execute() throws on any non-2xx, collapsing a
    // container-gone 404 into the same failure as an unreachable daemon. fetch()
    // hands back the status so a 404 can be told apart and skipped (see
    // docker_http_error / fetch_json_item). Docker responses are well under
    // fetch()'s 5 MB buffer cap, and it decodes chunked bodies for us.
    const http::response resp = client.fetch(endpoint, "", rq);
    if (!resp.is_2xx()) {
      throw docker_checks::docker_http_error(resp.status_code_, "HTTP " + std::to_string(resp.status_code_) + " " + resp.status_message_);
    }
    return resp.payload_;
  };
}
}  // namespace

bool CheckDocker::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "docker");

    // Bound to a fresh struct rather than the live one: the checks and the
    // facts round read the current snapshot on their own threads while this
    // runs, and it is swapped in whole once notify() has filled it.
    docker_checks::settings fresh;
    // clang-format off
    settings.alias().add_key_to_settings()
      .add_string("endpoint", sh::string_key(&fresh.endpoint, docker_checks::default_docker_endpoint()),
        "DOCKER ENDPOINT", "The local docker daemon socket: a named pipe (\\\\.\\pipe\\docker_engine) on Windows, a unix socket (/var/run/docker.sock) elsewhere.")
      .add_int("timeout", sh::int_key(&fresh.timeout, 10),
        "TIMEOUT", "Timeout for talking to the daemon, in seconds.", true)
      ;
    // clang-format on

    bool facts_daemon = false;
    bool facts_containers = false;
    bool facts_images = false;
    // clang-format off
    settings.alias().add_key_to_settings("facts")
      .add_bool(docker_facts::id_daemon, sh::bool_key(&facts_daemon, false),
        "DOCKER DAEMON FACTS",
        "Collect the daemon record of the `docker` fact set: the docker version, the OS and architecture it runs on, the kernel, the storage and "
        "cgroup drivers, the CPU and memory it sees and whether it is a swarm node. Not the container or image counts: those are monitoring, "
        "and they live in check_docker_info. One GET /info per facts round. Nothing is collected while this is off.")
      .add_bool(docker_facts::id_containers, sh::bool_key(&facts_containers, false),
        "DOCKER CONTAINERS FACTS",
        "Collect the `docker.containers` fact set: one record per container the daemon knows, stopped ones included - its names (the record id, "
        "the same value check_docker calls `names`), the image it was created from, when it was created, its published and exposed ports and "
        "the compose project and service it belongs to. Not its state: that is monitoring, and it lives in check_docker. Cheap - the same "
        "listing check_docker all=true does, re-read every facts round because containers come and go. Nothing is collected while this is off.")
      .add_bool(docker_facts::id_images, sh::bool_key(&facts_images, false),
        "DOCKER IMAGES FACTS",
        "Collect the `docker.images` fact set: one record per image the daemon holds - its image id (the record id, which does not move when a "
        "tag does), every tag, when it was built and its size. One GET /images/json per facts round. Nothing is collected while this is off.")
      ;
    // clang-format on

    bool diagnostics_containers = false;
    std::string diagnostics_interval;
    // clang-format off
    settings.alias().add_key_to_settings("diagnostics")
      .add_bool("containers", sh::bool_key(&diagnostics_containers, false),
        "DOCKER CONTAINERS DIAGNOSTICS",
        "Produce the docker.containers diagnostics table: every container the daemon knows, the ones in trouble first - its names (the same value "
        "check_docker calls `names`), image, state and the daemon's status line, how often it has been restarted, how it last exited and whether "
        "that was an out-of-memory kill, and when it last started. Never a command line, environment or mount. Read on a thread of its own "
        "every 'containers interval': one listing plus one inspect per container, at most " + std::to_string(docker_diagnostics::max_inspected) +
        " inspects a round, the containers that are not running first. Kept with a failed check and served on /api/v2/diagnostics while "
        "[/settings/core/failed checks] capture diagnostics is on. Container names, images and states leave the host with it.")
      .add_string("containers interval", sh::string_key(&diagnostics_interval, std::to_string(docker_diagnostics::default_interval_seconds) + "s"),
        "DOCKER CONTAINERS DIAGNOSTICS INTERVAL",
        "How often the containers are read while 'containers' is on. Duration, at least " + std::to_string(docker_diagnostics::min_interval_seconds) +
        "s, e.g. 30s.")
      ;
    // clang-format on

    settings.register_all();
    settings.notify();
    defaults_.set(fresh);

    // Which parts of the set fetchFacts builds is configuration, so it is
    // re-read on every load, a reload included: the core drops a set a
    // producer stops returning, and that is what turning it off means.
    facts_daemon_.store(facts_daemon);
    facts_containers_.store(facts_containers);
    facts_images_.store(facts_images);

    // The diagnostics reader is stopped and replaced on every load; off means
    // no thread at all and no section. The endpoint is the configured one,
    // held to the same rule as the checks (see is_local_docker_endpoint).
    const std::shared_ptr<docker_diagnostics::collector> previous = std::atomic_load(&diagnostics_);
    if (previous) previous->stop();
    std::shared_ptr<docker_diagnostics::collector> reader;
    if (diagnostics_containers && mode != NSCAPI::dontStart) {
      const std::string endpoint = fresh.endpoint.empty() ? docker_checks::default_docker_endpoint() : fresh.endpoint;
      std::string endpoint_error;
      if (!docker_checks::is_local_docker_endpoint(endpoint, endpoint_error)) {
        NSC_LOG_ERROR("Not producing the docker.containers diagnostics table: " + endpoint_error);
      } else {
        std::chrono::seconds interval(docker_diagnostics::default_interval_seconds);
        try {
          const long long seconds = str::format::stox_as_time_sec<long long>(diagnostics_interval, "s");
          if (seconds < docker_diagnostics::min_interval_seconds)
            throw std::invalid_argument("must be at least " + std::to_string(docker_diagnostics::min_interval_seconds) + " seconds");
          if (seconds > docker_diagnostics::max_interval_seconds) throw std::invalid_argument("must be at most 1 day");
          interval = std::chrono::seconds(seconds);
        } catch (const std::exception &e) {
          NSC_LOG_ERROR("Invalid containers interval (using the default " + std::to_string(docker_diagnostics::default_interval_seconds) +
                        "s): " + std::string(e.what()));
        }
        reader = std::make_shared<docker_diagnostics::collector>(make_daemon_fetcher(endpoint, fresh.timeout), endpoint, interval);
        if (previous) reader->seed(previous->get());
        reader->start();
      }
    }
    std::atomic_store(&diagnostics_, reader);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading: ");
    return false;
  }
  return true;
}

bool CheckDocker::unloadModule() {
  const std::shared_ptr<docker_diagnostics::collector> reader = std::atomic_load(&diagnostics_);
  if (reader) reader->stop();
  std::atomic_store(&diagnostics_, std::shared_ptr<docker_diagnostics::collector>());
  return true;
}

void CheckDocker::fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response) {
  // Copies the last refresh; nothing while the section is off, which is how
  // the core learns it was switched off.
  const std::shared_ptr<docker_diagnostics::collector> reader = std::atomic_load(&diagnostics_);
  if (!reader) return;
  docker_diagnostics::add_section(response, reader->get());
}

void CheckDocker::fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response) {
  docker_facts::selection what;
  what.daemon = facts_daemon_.load();
  what.containers = facts_containers_.load();
  what.images = facts_images_.load();
  if (!what.any()) return;

  // The startup round runs on the boot thread, and every producer after this
  // one in the round waits for it. A daemon that is hung, or a socket that
  // is there but not answering, holds the service start for the full
  // timeout - so, as CheckHyperV does, the set is claimed at startup and
  // collected on the first scheduled, reload or manual round, which run on
  // their own threads.
  if (request.reason() == "startup") {
    response.error(docker_facts::set_docker,
                   "Not collected during startup: the docker daemon is read on the first scheduled round, or now with a manual refresh");
    return;
  }

  // Every other round, whatever its reason: containers are started and
  // removed and images pulled under a running agent, and each part costs one
  // request to the daemon. The endpoint is the configured one - a facts
  // round has no request to take a `host=` from - and it is held to the same
  // rule as the checks hold theirs to (see is_local_docker_endpoint).
  const std::shared_ptr<const docker_checks::settings> defaults = defaults_.get();
  const std::string endpoint = defaults->endpoint.empty() ? docker_checks::default_docker_endpoint() : defaults->endpoint;
  std::string endpoint_error;
  if (!docker_checks::is_local_docker_endpoint(endpoint, endpoint_error)) {
    response.error(docker_facts::set_docker, endpoint_error);
    return;
  }
  try {
    const docker_facts::snapshot snap = docker_facts::gather(what, make_daemon_fetcher(endpoint, defaults->timeout), endpoint);
    docker_facts::publish(what, snap, std::time(nullptr), response);
  } catch (const std::exception &e) {
    // Named against the set rather than failing the round: the core keeps the
    // containers it already holds and reports why they are stale. A daemon
    // that is down for a minute must not blank the inventory.
    response.error(docker_facts::set_docker, utf8::utf8_from_native(e.what()));
  }
}

void CheckDocker::check_docker(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  docker_checks::check_containers(*defaults_.get(), request, response, &make_daemon_fetcher);
}

void CheckDocker::check_docker_info(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  docker_checks::check_info(*defaults_.get(), request, response, &make_daemon_fetcher);
}

void CheckDocker::check_docker_stats(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  docker_checks::check_stats(*defaults_.get(), request, response, &make_daemon_fetcher);
}

void CheckDocker::check_docker_restarts(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  docker_checks::check_restarts(*defaults_.get(), request, response, &make_daemon_fetcher);
}

void CheckDocker::check_docker_df(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  docker_checks::check_df(*defaults_.get(), request, response, &make_daemon_fetcher);
}
