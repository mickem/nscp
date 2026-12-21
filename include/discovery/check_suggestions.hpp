// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <discovery/check_recommender.hpp>
#include <discovery/discovery_api.hpp>
#include <map>
#include <string>
#include <vector>

// The checks worth adding on this host, as a caller sees them: the facts are
// read through the presence probes, the check recommender
// (discovery/check_recommender.hpp) turns them into checks, and this is the
// gathering around it and the JSON and text it is answered with - what
// discovery_api.hpp is to the module recommender.
namespace discovery_api {

struct check_suggestions {
  std::vector<discovery_checks::check> found;
  // A probe that failed is a note, not an error: the checks the other facts
  // support are still proposed.
  std::vector<std::string> notes;
};

// The modules whose presence probes the checks are worked out from, beside
// the system module: host.volumes (CheckDisk) and host.tasks
// (CheckTaskSched). A caller that can load them (the command line) does so
// first; one that is not loaded only means its facts are not there.
const std::vector<std::string> &fact_modules();

// The records of one presence probe as text fields, `id` among them. A probe
// that failed is a note. One nobody answers is no records, and a note too
// when it is `required`: the system module's probes are answered on every
// platform, so silence there means the module is not loaded.
std::vector<std::map<std::string, std::string>> read_records(const agent &agent, const std::string &probe, std::vector<std::string> &notes,
                                                             bool required = false);

// Read the facts - services, software, volumes, scheduled tasks - and work
// out the checks.
check_suggestions suggest_checks(const agent &agent);

// {"checks": [{id, module, command, arguments, why, tier, interval, baseline}], "notes": [..]}
std::string to_json(const check_suggestions &all);
// For a terminal: what was found on this host, then what every host is
// offered, each with its reason; then the notes.
std::string to_text(const check_suggestions &all);

}  // namespace discovery_api
