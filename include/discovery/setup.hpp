// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <discovery/check_recommender.hpp>
#include <discovery/discovery_api.hpp>
#include <discovery/target_settings.hpp>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// The setup wizard: from "installed" to "usefully monitored" in one pass.
//
// Three steps - pick the monitoring system (a target), pick the modules,
// accept suggested checks - and one function, make_plan(), that turns the
// three answers into the settings changes that implement them. Nothing is
// written here: a plan is a list of changes a caller shows and then applies.
//
// It is in libs/discovery beside the module suggestions for the same reason
// they are: `nscp setup` (service/setup_client.cpp) uses it now and the web
// UI is meant to, and both have to give the same plan for the same host and
// the same answers.
//
// Pure: what the configuration holds now, and how a password is hashed, come
// in as a `host`, so the plan is unit tested without one.
namespace discovery_setup {

using target_settings::setting;

// A plan that cannot be made: an answer is missing, a name is not known. The
// message is a sentence for the person who asked.
struct setup_error : std::runtime_error {
  explicit setup_error(const std::string &what) : std::runtime_error(what) {}
};

// --- Targets --------------------------------------------------------------

// One thing a target has to be told. An answer left out is read from the
// configuration (`path`/`key`, where the question has one), then from
// `fallback`; a required question with none of the three stops the plan.
struct question {
  std::string id;
  std::string title;
  std::string fallback;
  bool required = false;
  bool secret = false;
  // Where the answer is stored, so a second run keeps what the first wrote.
  std::string path;
  std::string key;
};

// How a check reaches the monitoring system.
enum class delivery {
  // An alias the server calls by name, without arguments.
  alias,
  // A schedule entry that submits the result on a channel.
  schedule,
  // A command Icinga 2 calls through the agent.
  icinga_command,
  // A check Op5Client registers with the server and submits.
  op5_check,
  // Nothing per check: the module's own sections, or scraped metrics.
  none
};

struct target {
  std::string id;
  std::string name;
  // The modules the target needs beside the ones its settings enable: what
  // delivers the checks (CheckHelpers for aliases, Scheduler for schedules).
  std::vector<std::string> modules;
  std::vector<question> questions;
  delivery how = delivery::none;
  // schedule: the channel results are submitted on.
  std::string channel;
  // What a check becomes, as a sentence for the person choosing.
  std::string becomes;
};

// A table in code, like the recommender's rules().
const std::vector<target> &targets();
// Throws setup_error naming the targets there are.
const target &find_target(const std::string &id);

// --- Check proposals --------------------------------------------------------

// A full check with the evidence it is proposed on: what the check
// recommender (discovery/check_recommender.hpp) makes of the facts the
// presence probes report. Nothing is proposed by a module.
using proposal = discovery_checks::check;
using discovery_checks::tier_optional;
using discovery_checks::tier_recommended;
using discovery_checks::valid_id;

struct proposals {
  std::vector<proposal> found;
  std::vector<std::string> notes;
};

// The modules whose presence probes the proposals are worked out from, beside
// the system module: host.volumes (CheckDisk) and host.tasks
// (CheckTaskSched). A caller that can load them (the command line) does so
// first; one that is not loaded only means its facts are not there.
const std::vector<std::string> &fact_modules();

// The records of one presence probe as text fields, `id` among them. A probe
// nobody answers is no records; one that failed is a note.
std::vector<std::map<std::string, std::string>> read_records(const discovery_api::agent &agent, const std::string &probe, std::vector<std::string> &notes);

// Read the facts - services, software, volumes, scheduled tasks - and work
// out the checks. The notes of `suggested` are not repeated.
proposals gather_proposals(const discovery_api::agent &agent, const discovery_api::suggestions &suggested);

// `recommended` (found on this host and recommended: what is preselected),
// `found` (everything found on this host), `all` (those and the checks every
// host is offered), `none`, or ids separated by commas. Throws setup_error
// for an id nothing proposes.
std::vector<proposal> select(const proposals &all, const std::string &selector);

// {"checks": [{id, module, command, arguments, why, tier, interval, baseline}], "notes": [..]}
std::string to_json(const proposals &all);
// For a terminal: what was found on this host, then what every host is
// offered, each with its reason.
std::string to_text(const proposals &all);

// --- The plan ---------------------------------------------------------------

// What the plan needs to know about the agent it is made for.
struct host {
  // The value a key has in the configuration; false when it has none.
  std::function<bool(const std::string &path, const std::string &key, std::string &value)> current;
  // How a web password is stored (nscp/password_hash.hpp).
  std::function<std::string(const std::string &password)> hash_password;
};

struct selection {
  // Answers to the target's questions, by question id.
  std::map<std::string, std::string> answers;
  // The check modules to enable.
  std::vector<std::string> modules;
  std::vector<proposal> checks;
};

struct change {
  std::string path;
  std::string key;
  std::string value;
  // What the key holds now, when it holds anything.
  bool replaces = false;
  std::string previous;
  bool secret = false;
};

struct plan {
  std::string target;
  std::string target_name;
  // Only what differs from the configuration: applying a plan twice changes
  // nothing the second time.
  std::vector<change> changes;
  // The checks the plan delivers (none for a target that takes none).
  std::vector<proposal> checks;
  std::vector<std::string> notes;
};

// Throws setup_error when an answer is missing or names no question.
plan make_plan(const target &to, const selection &chosen, const host &on);

// {"target": {id, name}, "checks": [..], "changes": [{path, key, value,
// previous?, secret}], "notes": [..]}; a secret's value is "***".
std::string to_json(const plan &p);
// The settings diff, for a terminal.
std::string to_text(const plan &p);

// --- Server-side definitions ------------------------------------------------

// What the configuration says is delivered to a target: read back from the
// keys a plan writes, so it also works later, without the wizard.
struct delivered {
  // The name the monitoring system knows this host by.
  std::string hostname;
  // id -> interval (empty where the target has none).
  std::vector<std::pair<std::string, std::string>> checks;
  // Target-specific: the Icinga endpoint name, the scrape user and port.
  std::map<std::string, std::string> details;
};

// What reading the configuration needs.
struct reader {
  std::function<std::vector<std::string>(const std::string &path)> keys;
  std::function<std::vector<std::string>(const std::string &path)> sections;
  std::function<std::string(const std::string &path, const std::string &key, const std::string &fallback)> get;
};

delivered read_delivered(const target &to, const reader &from, const std::string &hostname);

// Definitions for the monitoring server, as text to paste: Nagios service
// definitions, Icinga 2 objects, a Prometheus scrape job. A target that needs
// none answers a comment saying so.
std::string export_definitions(const target &to, const delivered &what);

}  // namespace discovery_setup
