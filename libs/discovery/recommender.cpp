// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <discovery/recommender.hpp>

#include <algorithm>
#include <cctype>

namespace discovery_recommender {

namespace {
std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}
}  // namespace

bool matches(const std::string &pattern, const std::string &name) {
  const std::string p = lower(pattern);
  const std::string n = lower(name);
  if (!p.empty() && p.back() == '*') return n.compare(0, p.size() - 1, p, 0, p.size() - 1) == 0;
  return p == n;
}

const std::vector<rule> &rules() {
  static const std::vector<rule> all = {
      {"CheckHyperV",
       {"check_hyperv_host", "check_hyperv_cpu", "check_hyperv_vms", "check_hyperv_switches"},
       "Hyper-V",
       {"vmms"},
       {}},
      {"CheckMSSQL",
       {"check_mssql", "check_mssql_databases", "check_mssql_backup", "check_mssql_jobs"},
       "SQL Server",
       {"MSSQLSERVER", "MSSQL$*", "mssql-server"},
       {"mssql-server"}},
      {"CheckMySQL",
       {"check_mysql"},
       "MySQL or MariaDB",
       {"MySQL", "MySQL5*", "MySQL8*", "MariaDB", "mysql", "mysqld", "mariadb"},
       // Windows lists the server as "MariaDB 11.4 (x64)": the version after
       // the name is what tells it from "MariaDB Connector C 64-bit" and
       // "MariaDB ODBC Driver", client libraries with nothing to monitor.
       {"mysql-server*", "mariadb-server*", "MySQL Server*", "MariaDB 1*", "MariaDB 2*"}},
      {"CheckDocker",
       {"check_docker", "check_docker_info", "check_docker_stats"},
       "Docker",
       {"docker", "com.docker.service"},
       // Rancher Desktop serves the Docker API too (with its default moby
       // engine): "Rancher Desktop" on Windows, rancher-desktop on Linux.
       {"docker-ce", "docker.io", "docker-engine", "moby-engine", "Docker Desktop*", "Rancher Desktop*", "rancher-desktop"}},
      {"CheckProxmox",
       {"check_proxmox", "check_proxmox_nodes", "check_proxmox_storage", "check_proxmox_vms"},
       "Proxmox VE",
       // pveproxy serves the API the module talks to, pvedaemon is the
       // privileged half behind it, pve-cluster the cluster file system
       // (pmxcfs) every node runs, standalone or not. pve-manager is the
       // package that carries them all.
       {"pveproxy", "pvedaemon", "pve-cluster"},
       {"pve-manager"}},
      {"CheckWindowsApps",
       {"check_iis_app_pools", "check_iis_sites", "check_iis_worker_processes", "check_iis_request_queues"},
       "IIS web server",
       // W3SVC only: WAS (process activation) is also installed for WCF
       // non-HTTP activation on a host with no web server.
       {"W3SVC"},
       {}},
  };
  return all;
}

const std::vector<baseline_rule> &baseline() {
  static const std::vector<baseline_rule> all = {
      {"CheckSystem", {"check_cpu", "check_memory", "check_uptime", "check_service"}, "CPU, memory, uptime and services: worth watching on every host."},
      {"CheckDisk", {"check_drivesize"}, "Free space on the drives: worth watching on every host."},
      {"CheckEventLog", {"check_eventlog"}, "Errors in the Windows event log: worth watching on every Windows host."},
  };
  return all;
}

std::vector<recommendation> recommend(const observed &host, const std::function<bool(const std::string &module)> &available,
                                      const std::function<bool(const std::string &module)> &loaded) {
  std::vector<recommendation> out;
  for (const rule &r : rules()) {
    if (!available(r.module)) continue;
    // Three kinds of service: running; present in another or an unknown
    // state (macOS reports none, Windows says starting or paused); and
    // stopped, which only an explicit "stopped" is. Reading an unknown state
    // as stopped would tell the user something nobody observed.
    std::string running, present, present_state, stopped, installed;
    for (const std::pair<const std::string, std::string> &service : host.services) {
      for (const std::string &pattern : r.services) {
        if (!matches(pattern, service.first)) continue;
        const std::string state = lower(service.second);
        if (state == "running") {
          if (running.empty()) running = service.first;
        } else if (state == "stopped") {
          if (stopped.empty()) stopped = service.first;
        } else if (present.empty()) {
          present = service.first;
          present_state = state;
        }
      }
    }
    for (const std::string &package : host.software) {
      for (const std::string &pattern : r.software) {
        if (installed.empty() && matches(pattern, package)) installed = package;
      }
    }
    std::string evidence;
    if (!running.empty()) {
      evidence = "The " + r.what + " service is running (service " + running + ").";
    } else if (!present.empty()) {
      evidence = "The " + r.what + " service is installed (service " + present + (present_state.empty() ? "" : ", " + present_state) + ").";
    } else if (!installed.empty()) {
      evidence = r.what + " is installed (" + installed + ").";
    } else if (!stopped.empty()) {
      evidence = "The " + r.what + " service is installed but not running (service " + stopped + ").";
    } else {
      continue;
    }
    out.push_back(recommendation{r.module, loaded(r.module), r.commands, evidence, false});
  }
  // After what was found: the modules every host wants, whatever runs on it.
  // `available` is what keeps CheckEventLog off a Linux host.
  for (const baseline_rule &b : baseline()) {
    if (!available(b.module)) continue;
    out.push_back(recommendation{b.module, loaded(b.module), b.commands, b.why, true});
  }
  return out;
}

}  // namespace discovery_recommender
