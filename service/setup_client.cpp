// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "setup_client.hpp"

#include <algorithm>
#include <boost/asio/ip/host_name.hpp>
#include <boost/json.hpp>
#include <cctype>
#include <iostream>
#include <nscp/password_hash.hpp>
#include <set>
#include <str/utf8.hpp>

#include "../libs/settings_manager/settings_manager_impl.h"

#ifdef WIN32
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace ds = discovery_setup;

namespace {

std::string trim(const std::string &s) {
  std::size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

// Stop the terminal echoing while a secret is typed. Does nothing when stdin
// is not a terminal (a script piping the answers in).
class echo_off {
#ifdef WIN32
  HANDLE handle_;
  DWORD mode_;
  bool changed_;

 public:
  echo_off() : handle_(GetStdHandle(STD_INPUT_HANDLE)), mode_(0), changed_(false) {
    if (handle_ != INVALID_HANDLE_VALUE && GetConsoleMode(handle_, &mode_)) changed_ = SetConsoleMode(handle_, mode_ & ~ENABLE_ECHO_INPUT) != 0;
  }
  ~echo_off() {
    if (changed_) SetConsoleMode(handle_, mode_);
  }
#else
  termios saved_;
  bool changed_;

 public:
  echo_off() : saved_(), changed_(false) {
    if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &saved_) != 0) return;
    termios quiet = saved_;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    changed_ = tcsetattr(STDIN_FILENO, TCSANOW, &quiet) == 0;
  }
  ~echo_off() {
    if (changed_) tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
  }
#endif
  bool changed() const { return changed_; }
};

// One line from the person at the prompt; false at end of input.
bool ask(const std::string &prompt, std::string &answer, const bool secret = false) {
  std::cout << prompt << std::flush;
  bool ok;
  if (secret) {
    const echo_off quiet;
    ok = static_cast<bool>(std::getline(std::cin, answer));
    if (quiet.changed()) std::cout << std::endl;
  } else {
    ok = static_cast<bool>(std::getline(std::cin, answer));
  }
  answer = trim(answer);
  return ok;
}

std::string this_host() {
  try {
    return boost::asio::ip::host_name();
  } catch (...) {
    return "localhost";
  }
}

}  // namespace

discovery_setup::host nsclient_core::setup_client::host() const {
  const settings::instance_ptr settings = settings_manager::get_core()->get();
  ds::host on;
  on.current = [settings](const std::string &path, const std::string &key, std::string &value) {
    if (!settings->has_key(path, key)) return false;
    value = settings->get_string(path, key, "");
    return true;
  };
  on.hash_password = [](const std::string &password) { return password_hash::hash_password(password); };
  on.sections = [settings](const std::string &path) {
    const settings::settings_interface::string_list sections = settings->get_sections(path);
    return std::vector<std::string>(sections.begin(), sections.end());
  };
  return on;
}

int nsclient_core::setup_client::list_targets(const bool json) {
  if (json) {
    boost::json::array out;
    for (const ds::target &t : ds::targets()) {
      boost::json::object node;
      node["id"] = t.id;
      node["name"] = t.name;
      node["becomes"] = t.becomes;
      boost::json::array questions;
      for (const ds::question &q : t.questions) {
        boost::json::object item;
        item["id"] = q.id;
        item["title"] = q.title;
        item["default"] = q.fallback;
        item["required"] = q.required;
        item["secret"] = q.secret;
        questions.push_back(item);
      }
      node["settings"] = questions;
      out.push_back(node);
    }
    std::cout << boost::json::serialize(out) << std::endl;
    return 0;
  }
  std::cout << "Targets:";
  for (const ds::target &t : ds::targets()) {
    std::cout << "\n  " << t.id << ": " << t.name << "\n    A check becomes: " << t.becomes;
    for (const ds::question &q : t.questions) {
      std::cout << "\n    --set " << q.id << "=" << (q.required ? "<" + q.title + ">" : "... " + q.title + (q.fallback.empty() ? "" : " (" + q.fallback + ")"));
    }
  }
  std::cout << std::endl;
  return 0;
}

int nsclient_core::setup_client::run(setup_options options) {
  try {
    // --- Step 1: the monitoring system.
    if (options.target.empty()) {
      if (!options.interactive) {
        std::cerr << "Say which monitoring system to set up: --target <id> (see: nscp setup --list-targets)" << std::endl;
        return 1;
      }
      std::cout << "Which monitoring system receives the checks?" << std::endl;
      for (const ds::target &t : ds::targets()) std::cout << "  " << t.id << ": " << t.name << std::endl;
      if (!ask("Target: ", options.target) || options.target.empty()) {
        std::cerr << "No target chosen, nothing was written." << std::endl;
        return 1;
      }
    }
    const ds::target &to = ds::find_target(options.target);
    ds::host on = host();

    ds::selection chosen;
    for (const std::string &pair : options.set) {
      const std::size_t eq = pair.find('=');
      if (eq == std::string::npos || eq == 0) {
        std::cerr << "--set takes key=value, got: " << pair << std::endl;
        return 1;
      }
      chosen.answers[trim(pair.substr(0, eq))] = pair.substr(eq + 1);
    }
    if (options.interactive) {
      for (const ds::question &q : to.questions) {
        if (chosen.answers.count(q.id) > 0) continue;
        std::string now;
        const bool stored = ds::configured(to, q, on, now);
        const std::string shown = q.secret ? (stored ? "keep the current one" : "") : (stored ? now : q.fallback);
        std::string title = q.title;
        if (!title.empty()) title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
        std::string answer;
        if (!ask(title + (shown.empty() ? "" : " [" + shown + "]") + ": ", answer, q.secret)) break;
        if (!answer.empty()) chosen.answers[q.id] = answer;
      }
    }

    // --- Step 2: the modules.
    const discovery_api::suggestions suggested = discovery_api::suggest(discovery_.agent());
    // The checks are worked out from the same probes and more, so their
    // notes cover what the module suggestions could not look at.
    const ds::proposals proposed = discovery_.check_suggestions();
    for (const std::string &note : proposed.notes) std::cerr << "Could not look at all of the host: " << note << std::endl;
    const discovery_api::modules known = discovery_api::list_modules(discovery_.agent());

    // Enabled by the configuration, under its own name or an alias: anything
    // loaded that this run did not load itself.
    const auto active = [&](const std::string &module) {
      return known.enabled.count(module) > 0 || (known.loaded.count(module) > 0 && !discovery_.loaded_for_run(module));
    };
    on.loaded = active;
    std::set<std::string> usable;
    for (const std::string &module : known.available) {
      if (active(module)) usable.insert(module);
    }
    if (options.interactive) {
      std::string pending;
      for (const discovery_recommender::recommendation &r : suggested.found) {
        if (!active(r.module)) pending += "\n  " + r.module + ": " + r.evidence;
      }
      if (!pending.empty()) {
        std::cout << "Modules that fit this host and are not enabled:" << pending << std::endl;
        std::string answer;
        if (ask("Modules to enable (suggested, none, or names separated by commas) [" + options.modules + "]: ", answer) && !answer.empty()) {
          options.modules = answer;
        }
      }
    }
    const std::string which = trim(options.modules);
    if (which == "suggested" || which.empty()) {
      for (const discovery_recommender::recommendation &r : suggested.found) {
        usable.insert(r.module);
        if (!active(r.module)) chosen.modules.push_back(r.module);
      }
      // And the module of a check proposed for something found here: a
      // scheduled task is evidence for CheckTaskSched as much as for the check.
      for (const ds::proposal &p : proposed.found) {
        if (p.baseline || p.tier != ds::tier_recommended || !usable.insert(p.module).second) continue;
        if (!active(p.module)) chosen.modules.push_back(p.module);
      }
    } else if (which != "none") {
      std::string rest = which;
      while (!rest.empty()) {
        const std::size_t comma = rest.find(',');
        const std::string module = trim(rest.substr(0, comma));
        rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
        if (module.empty()) continue;
        if (known.available.count(module) == 0) {
          std::cerr << "No module called " << module << " in this installation (see: nscp discovery --suggest)" << std::endl;
          return 1;
        }
        usable.insert(module);
        if (!active(module)) chosen.modules.push_back(module);
      }
    }

    // --- Step 3: the checks, from the modules that will be there to run them.
    ds::proposals offered;
    for (const ds::proposal &p : proposed.found) {
      if (usable.count(p.module) > 0) offered.found.push_back(p);
    }
    if (options.interactive && to.how != ds::delivery::none && !offered.found.empty()) {
      std::cout << "Proposed checks:" << std::endl << discovery_api::to_text(offered) << std::endl;
      std::string answer;
      if (ask("Checks to add (recommended, found, all, none, or names separated by commas) [" + options.checks + "]: ", answer) && !answer.empty()) {
        options.checks = answer;
      }
    }
    chosen.checks = ds::select(offered, options.checks);

    // --- The plan: shown whole before anything is written.
    const ds::plan plan = ds::make_plan(to, chosen, on);
    std::cout << (options.json ? ds::to_json(plan) : ds::to_text(plan)) << std::endl;
    if (plan.changes.empty() || options.dry_run) return 0;
    if (!options.yes) {
      std::string answer;
      if (!options.interactive || !ask("Write these changes to the configuration? [y/N]: ", answer) || (answer != "y" && answer != "Y" && answer != "yes")) {
        // stderr, so --json on stdout stays the plan and nothing else.
        std::cerr << "Nothing was written. Pass --yes to apply the changes." << std::endl;
        return 0;
      }
    }

    const settings::instance_ptr settings = settings_manager::get_core()->get();
    for (const ds::change &c : plan.changes) settings->set_string(c.path, c.key, c.value);
    // Nothing is reported as written until it is on disk.
    try {
      settings->save(false);
    } catch (const std::exception &e) {
      std::cerr << "Could not save the configuration, so nothing was set up: " << utf8::utf8_from_native(e.what()) << std::endl;
      return 1;
    } catch (...) {
      std::cerr << "Could not save the configuration, so nothing was set up." << std::endl;
      return 1;
    }
    std::cerr << "Wrote " << plan.changes.size() << (plan.changes.size() == 1 ? " change" : " changes") << ". Restart the service for "
              << (plan.changes.size() == 1 ? "it" : "them") << " to take effect. What the monitoring server needs: nscp setup --export --target " << to.id
              << std::endl;
    return 0;
  } catch (const ds::setup_error &e) {
    std::cerr << e.what() << std::endl;
    return 1;
  }
}

int nsclient_core::setup_client::export_definitions(const std::string &target) {
  try {
    if (target.empty()) {
      std::cerr << "Say which monitoring system to export for: --export --target <id> (see: nscp setup --list-targets)" << std::endl;
      return 1;
    }
    const ds::target &to = ds::find_target(target);
    const settings::instance_ptr settings = settings_manager::get_core()->get();
    ds::reader from;
    from.keys = [settings](const std::string &path) {
      const settings::settings_interface::string_list keys = settings->get_keys(path);
      return std::vector<std::string>(keys.begin(), keys.end());
    };
    from.sections = [settings](const std::string &path) {
      const settings::settings_interface::string_list sections = settings->get_sections(path);
      return std::vector<std::string>(sections.begin(), sections.end());
    };
    from.get = [settings](const std::string &path, const std::string &key, const std::string &fallback) {
      const std::string value = settings->get_string(path, key, fallback);
      return value.empty() ? fallback : value;
    };
    // The name results are submitted under, where the target has one set.
    std::string hostname = this_host();
    for (const ds::question &q : to.questions) {
      if (q.id != "hostname") continue;
      const std::string configured = from.get(q.path, q.key, "");
      if (!configured.empty() && configured != "auto") hostname = configured;
    }
    std::cout << ds::export_definitions(to, ds::read_delivered(to, from, hostname));
    return 0;
  } catch (const ds::setup_error &e) {
    std::cerr << e.what() << std::endl;
    return 1;
  }
}
