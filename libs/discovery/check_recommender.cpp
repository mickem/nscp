// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <discovery/check_recommender.hpp>

#include <discovery/recommender.hpp>

#include <algorithm>
#include <cctype>

namespace discovery_checks {

namespace {
using discovery_recommender::matches;

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// Letters and digits kept, lower case; everything else one underscore.
std::string slug(const std::string &text) {
  std::string name;
  for (const char c : text) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (!name.empty() && name.back() != '_') {
      name += '_';
    }
  }
  while (!name.empty() && name.back() == '_') name.pop_back();
  return name;
}

bool drive_letter(const std::string &drive) {
  return (drive.size() == 2 || (drive.size() == 3 && drive[2] == '\\')) && std::isalpha(static_cast<unsigned char>(drive[0])) && drive[1] == ':';
}

std::string size_text(const unsigned long long bytes) {
  const char *const units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < 5) {
    value /= 1024.0;
    ++unit;
  }
  return std::to_string(static_cast<unsigned long long>(value + 0.5)) + " " + units[unit];
}

// A value that can stand in `key=value` on an alias line. One with a space
// is quoted as a whole argument by the caller; one with a quote or a
// backslash cannot be written safely and is left out.
bool writable(const std::string &value) {
  if (value.empty()) return false;
  for (const char c : value) {
    if (c == '"' || c == '\'' || c == '\\' || static_cast<unsigned char>(c) < 0x20) return false;
  }
  return true;
}

std::string argument(const std::string &key_value) {
  return key_value.find(' ') == std::string::npos ? key_value : "\"" + key_value + "\"";
}

// FNV-1a, as eight hex digits: a short stable stand-in for a name an id
// cannot carry.
std::string hash8(const std::string &text) {
  unsigned int h = 2166136261u;
  for (const char c : text) {
    h ^= static_cast<unsigned char>(c);
    h *= 16777619u;
  }
  const char *const digits = "0123456789abcdef";
  std::string out(8, '0');
  for (int i = 7; i >= 0; --i, h >>= 4) out[i] = digits[h & 0xf];
  return out;
}

// `prefix` + the name as an id. A name with no ASCII letter or digit in it
// (Cyrillic, CJK) would leave the bare prefix, the same for every such name,
// so it gets a hash of the name instead.
std::string named_id(const std::string &prefix, const std::string &name) {
  const std::string part = slug(name);
  return prefix + (part.empty() ? "x" + hash8(name) : part);
}

const std::size_t max_id = 64;

struct collector {
  std::vector<check> out;
  std::set<std::string> taken;
  std::vector<std::string> *notes = nullptr;

  void note(const std::string &text) {
    if (notes != nullptr) notes->push_back(text);
  }

  // False when the check was not added: it cannot be named, or is the same
  // command line as one already there.
  bool add(check c) {
    if (c.command.empty()) return false;
    // Too long for an id: cut, with a hash of the whole so two long names
    // that share a beginning stay apart.
    if (c.id.size() > max_id) c.id = c.id.substr(0, max_id - 9) + "_" + hash8(c.id);
    if (!valid_id(c.id)) {
      note("The check " + c.command_line() + " was left out: nothing usable to name it by.");
      return false;
    }
    if (taken.count(c.id) > 0) {
      // The same check twice (two tasks of one title, a volume listed
      // twice) is one check. Two different checks under one name - names
      // that differ only in what an id cannot carry - both stay, the later
      // one numbered.
      for (const check &other : out) {
        if (other.id == c.id && other.command_line() == c.command_line()) return false;
      }
      const std::string base = c.id.substr(0, max_id - 4);
      int n = 2;
      while (n < 1000 && taken.count(base + "_" + std::to_string(n)) > 0) ++n;
      if (n >= 1000) {
        note("The check " + c.command_line() + " was left out: too many checks share the name " + c.id + ".");
        return false;
      }
      c.id = base + "_" + std::to_string(n);
    }
    taken.insert(c.id);
    if (c.interval.empty()) c.interval = default_interval;
    out.push_back(c);
    return true;
  }
};

const software_rule *known_service(const std::string &name) {
  for (const software_rule &r : software()) {
    for (const std::string &pattern : r.services) {
      if (matches(pattern, name)) return &r;
    }
  }
  return nullptr;
}

// --- Services of known software --------------------------------------------

void service_checks(const host &found, const std::function<bool(const std::string &)> &available, collector &to) {
  if (!available("CheckSystem")) return;
  for (const service &s : found.services) {
    const software_rule *rule = known_service(s.name);
    // Only a service that is meant to run: one started by hand, or disabled,
    // is not a problem when it is stopped.
    if (rule == nullptr || !starts_automatically(s.start_type) || !writable(s.name)) continue;
    check c;
    c.id = named_id("service_", s.name);
    c.module = "CheckSystem";
    c.command = "check_service";
    c.arguments = argument("service=" + s.name);
    c.tier = tier_recommended;
    const std::string state = lower(s.state);
    c.why = rule->what + ": the service " + s.name + " starts automatically" +
            (state.empty() ? "" : (state == "running" ? " and is running" : " and is " + state + " now")) + ".";
    to.add(c);
  }
}

// --- Volumes ----------------------------------------------------------------

// True when every volume the host listed got its own check, so a check of
// all drives would add nothing. A cd-rom is not a volume that fills up and
// does not count; a volume whose drive cannot be written on an alias line
// (one mounted in a folder, a path with a space) does.
bool volume_checks(const host &found, const std::function<bool(const std::string &)> &available, collector &to) {
  if (!available("CheckDisk")) return false;
  bool all = !found.volumes.empty();
  for (const volume &v : found.volumes) {
    std::string kind;
    check c;
    if (v.type == "fixed") {
      c.tier = tier_recommended;
      kind = "Fixed";
    } else if (v.type == "removable") {
      c.tier = tier_optional;
      kind = "Removable";
    } else if (v.type == "remote") {
      c.tier = tier_optional;
      kind = "Remote";
    } else {
      if (v.type != "cdrom") all = false;
      continue;
    }
    const std::string drive = drive_argument(v.id);
    if (drive.empty()) {
      all = false;
      continue;
    }
    c.id = drive_id(v.id);
    c.module = "CheckDisk";
    c.command = "check_drivesize";
    c.arguments = "drive=" + drive;
    std::string what = v.filesystem;
    if (v.size_bytes > 0) what += (what.empty() ? "" : ", ") + size_text(v.size_bytes);
    c.why = kind + " volume " + drive + (what.empty() ? "" : " (" + what + ")") + ": free space.";
    if (v.type == "remote") c.why += " Optional: the check waits on the server the volume is on.";
    if (v.type == "removable") c.why += " Optional: the volume may not be there.";
    to.add(c);
  }
  return all;
}

// --- The checks of modules whose software is here ---------------------------

void module_checks(const host &found, const std::function<bool(const std::string &)> &available, collector &to) {
  for (const discovery_recommender::rule &r : discovery_recommender::rules()) {
    if (!available(r.module)) continue;
    // In use: a service of it runs, or starts with the host. Only installed
    // (a package, a stopped service started by hand) is offered, not
    // preselected: the module's checks would have nothing to talk to.
    std::string in_use, present;
    for (const service &s : found.services) {
      for (const std::string &pattern : r.services) {
        if (!matches(pattern, s.name)) continue;
        if (lower(s.state) == "running") {
          if (in_use.empty()) in_use = "the service " + s.name + " is running";
        } else if (starts_automatically(s.start_type)) {
          if (in_use.empty()) in_use = "the service " + s.name + " starts automatically";
        } else if (present.empty()) {
          present = "the service " + s.name + " is installed" + (s.state.empty() ? "" : " (" + lower(s.state) + ")");
        }
      }
    }
    for (const std::string &package : found.software) {
      for (const std::string &pattern : r.software) {
        if (present.empty() && matches(pattern, package)) present = package + " is installed";
      }
    }
    if (in_use.empty() && present.empty()) continue;
    for (const std::string &command : r.commands) {
      check c;
      // Without `check_`: an alias cannot carry the name of its command.
      c.id = lower(command.compare(0, 6, "check_") == 0 ? command.substr(6) : command + "_check");
      c.module = r.module;
      c.command = command;
      c.tier = in_use.empty() ? tier_optional : tier_recommended;
      c.why = r.what + ": " + (in_use.empty() ? present + ". Optional: nothing of it was seen running." : in_use + ".");
      to.add(c);
    }
  }
}

// --- Scheduled tasks ---------------------------------------------------------

void task_checks(const host &found, const std::function<bool(const std::string &)> &available, collector &to) {
  if (!available("CheckTaskSched")) return;
  for (const task &t : found.tasks) {
    // A Task Scheduler path only. A systemd timer (`logrotate.timer`) is
    // listed by the same probe, but nothing in it tells the operator's
    // timers from the ones the distribution ships, and a check for each of
    // those is noise.
    if (t.id.empty() || t.id[0] != '\\') continue;
    // The tasks Windows ships with are not the operator's to watch either.
    if (!t.enabled || t.hidden || lower(t.id).compare(0, 11, "\\microsoft\\") == 0) continue;
    const std::string name = t.name.empty() ? t.id.substr(t.id.find_last_of('\\') + 1) : t.name;
    if (!writable(name)) continue;
    check c;
    c.id = named_id("task_", name);
    c.module = "CheckTaskSched";
    c.command = "check_tasksched";
    // By title: a path has backslashes, which an alias line reads as escapes.
    c.arguments = "\"filter=title = '" + name + "'\"";
    c.why = "Scheduled task " + t.id + " is enabled: the result of its last run.";
    // The updaters every vendor installs: real tasks, seldom worth a page.
    if (lower(name).find("update") != std::string::npos) {
      c.tier = tier_optional;
      c.why += " Optional: it looks like a software updater.";
    } else {
      c.tier = tier_recommended;
    }
    to.add(c);
  }
}

// --- Events of the roles the host has ---------------------------------------

void event_checks(const host &found, const std::function<bool(const std::string &)> &available, collector &to) {
  if (!available("CheckEventLog")) return;
  for (const software_rule &r : software()) {
    if (r.event_ids.empty()) continue;
    std::string role;
    for (const service &s : found.services) {
      for (const std::string &pattern : r.services) {
        if (role.empty() && matches(pattern, s.name) && (lower(s.state) == "running" || starts_automatically(s.start_type))) role = s.name;
      }
    }
    if (role.empty()) continue;
    std::string ids;
    for (const int id : r.event_ids) ids += (ids.empty() ? "" : ", ") + std::to_string(id);
    check c;
    c.id = "events_" + slug(r.what);
    c.module = "CheckEventLog";
    c.command = "check_eventlog";
    c.arguments = argument("file=" + r.event_log) + " scan-range=-24h \"filter=id in (" + ids + ")" +
                  (r.event_source.empty() ? "" : " and source like '" + r.event_source + "'") + "\" \"critical=count > 0\"";
    c.tier = tier_recommended;
    c.why = r.what + " (service " + role + "): " + r.event_what + " in the " + r.event_log + " log (event " + ids + ").";
    to.add(c);
  }
}

}  // namespace

const std::vector<software_rule> &software() {
  // The event ids are the vendors' documented ones; each is to be checked on
  // a real host as it is relied on, like the service names.
  static const std::vector<software_rule> all = {
      {"SQL Server", {"MSSQLSERVER", "MSSQL$*", "mssql-server"}, "Application", "MSSQL", {823, 824, 825, 1105, 9002},
       "I/O errors, a full filegroup or a full transaction log"},
      {"SQL Server Agent", {"SQLSERVERAGENT", "SQLAgent$*"}, "", "", {}, ""},
      {"IIS web server", {"W3SVC"}, "System", "WAS", {5002, 5009, 5010, 5011}, "an application pool that was disabled or a worker process that died"},
      {"Active Directory Domain Services", {"NTDS"}, "Directory Service", "", {1311, 1864, 2042}, "replication that fails or has not happened for too long"},
      {"DNS server", {"DNS"}, "DNS Server", "", {4013, 4015}, "a DNS server that cannot read its zones from the directory"},
      {"DHCP server", {"DHCPServer"}, "", "", {}, ""},
      {"Failover cluster", {"ClusSvc"}, "System", "FailoverClustering", {1069, 1135, 1177}, "a failed resource, a node removed from the cluster or lost quorum"},
      {"Hyper-V", {"vmms"}, "", "", {}, ""},
      {"Exchange", {"MSExchangeIS", "MSExchangeTransport"}, "", "", {}, ""},
      {"Docker", {"docker", "com.docker.service", "containerd"}, "", "", {}, ""},
      {"MySQL or MariaDB", {"MySQL", "MySQL5*", "MySQL8*", "MariaDB", "mysqld"}, "", "", {}, ""},
      {"PostgreSQL", {"postgresql", "postgresql-*", "postgresql@*"}, "", "", {}, ""},
      {"nginx", {"nginx"}, "", "", {}, ""},
      {"Apache web server", {"apache2", "httpd", "Apache2*"}, "", "", {}, ""},
      {"Redis", {"redis", "redis-server"}, "", "", {}, ""},
      {"MongoDB", {"mongod", "MongoDB"}, "", "", {}, ""},
      {"RabbitMQ", {"rabbitmq-server", "RabbitMQ"}, "", "", {}, ""},
      {"Elasticsearch", {"elasticsearch", "elasticsearch-service-x64"}, "", "", {}, ""},
      {"Proxmox VE", {"pveproxy", "pvedaemon", "pve-cluster"}, "", "", {}, ""},
      {"SSH server", {"ssh", "sshd"}, "", "", {}, ""},
      {"cron", {"cron", "crond"}, "", "", {}, ""},
  };
  return all;
}

bool valid_id(const std::string &id) {
  if (id.empty() || id.size() > 64) return false;
  for (const char c : id) {
    if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_') return false;
  }
  return true;
}

std::string drive_id(const std::string &drive) {
  if (drive == "/") return "disk_root";
  const std::string name = slug(drive);
  return name.empty() ? std::string() : "disk_" + name;
}

std::string drive_argument(const std::string &drive) {
  // `C:` rather than `C:\`: a trailing backslash is an escape on an alias
  // line, and check_drivesize takes the letter either way.
  if (drive_letter(drive)) return drive.substr(0, 2);
  if (drive.empty() || drive[0] != '/') return std::string();
  for (const char c : drive) {
    if (std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'' || c == '\\') return std::string();
  }
  return drive;
}

bool starts_automatically(const std::string &start_type) {
  const std::string how = lower(start_type);
  // Windows: auto, delayed, and both with a trigger. systemd: enabled and
  // enabled-runtime. launchd: enabled.
  return how.compare(0, 4, "auto") == 0 || how.compare(0, 7, "delayed") == 0 || how.compare(0, 7, "enabled") == 0;
}

std::vector<check> recommend(const host &found, const std::function<bool(const std::string &module)> &available, std::vector<std::string> *notes) {
  collector to;
  to.notes = notes;
  service_checks(found, available, to);
  const bool every_volume = volume_checks(found, available, to);
  module_checks(found, available, to);
  task_checks(found, available, to);
  event_checks(found, available, to);
  // After what was found: the checks every host is offered, by name. Never
  // preselected - nothing on this host speaks for them in particular.
  // One is left out: check_drivesize for all drives, when every volume got a
  // check of its own and "all drives" would only be a second alert for the
  // same full disk. The others stay whatever was found - a check of one
  // service does not watch the rest, nor do one role's event ids stand in
  // for the errors in the log.
  std::set<std::string> covered;
  if (every_volume) covered.insert("check_drivesize");
  for (const discovery_recommender::baseline_rule &b : discovery_recommender::baseline()) {
    if (!available(b.module)) continue;
    for (const std::string &command : b.commands) {
      if (covered.count(command) > 0) continue;
      check c;
      c.id = lower(command.compare(0, 6, "check_") == 0 ? command.substr(6) : command + "_check");
      c.module = b.module;
      c.command = command;
      c.tier = tier_optional;
      c.why = b.why;
      c.baseline = true;
      to.add(c);
    }
  }
  return to.out;
}

}  // namespace discovery_checks
