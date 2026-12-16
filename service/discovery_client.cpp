// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "discovery_client.hpp"

#include <client/discovery_renderer.hpp>
#include <iostream>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <str/utf8.hpp>

#include "../libs/settings_manager/settings_manager_impl.h"
#include "registry_query_handler.hpp"

nsclient_core::discovery_client::discovery_client(std::shared_ptr<NSClient> core) : core_(std::move(core)), started_(false) {
  if (!core_->load_configuration_1()) {
    std::cerr << "Discovery: failed to read the boot configuration (see the log above)" << std::endl;
    return;
  }
  if (!core_->load_configuration_2(true)) {
    std::cerr << "Discovery: failed to boot (see the log above)" << std::endl;
    return;
  }
  // From here on plugins may be running, so the destructor has to stop them
  // whatever happens next.
  started_ = true;
  if (!core_->boot_load_active_plugins()) {
    std::cerr << "Discovery: failed to load the enabled modules (see the log above)" << std::endl;
  }
  // The presence probes are the system module's. It is loaded for this run
  // when the configuration does not enable it; by module name, so one enabled
  // under an alias is not loaded a second time.
  if (discovery_api::list_modules(agent()).loaded.count(discovery_api::system_module) == 0) {
    if (core_->boot_load_single_plugin(discovery_api::system_module)) {
      loaded_for_run_.insert(discovery_api::system_module);
    } else {
      std::cerr << "Discovery: could not load " << discovery_api::system_module << ", which says what is installed and running on this host" << std::endl;
    }
  }
  // dontStart: the probes read the host when asked, so nothing a module would
  // start for a running agent (collectors, listeners, schedules) is needed.
  if (!core_->boot_start_plugins(false)) {
    std::cerr << "Discovery: failed to start the modules (see the log above)" << std::endl;
  }
}

nsclient_core::discovery_client::~discovery_client() {
  if (!started_) return;
  try {
    core_->stop_nsclient();
  } catch (...) {
    // Nothing useful to say on the way out.
  }
}

discovery_api::agent nsclient_core::discovery_client::agent() const {
  const std::shared_ptr<NSClient> core = core_;
  const auto discovery = [core](const PB::Discovery::DiscoveryRequestMessage::Request::Command command, const std::string &probe, const std::string &module) {
    PB::Discovery::DiscoveryRequestMessage message;
    PB::Discovery::DiscoveryRequestMessage::Request *payload = message.add_payload();
    payload->set_command(command);
    payload->set_probe(probe);
    payload->set_module(module);
    try {
      return core->get_plugin_manager()->query_discovery(message.SerializeAsString());
    } catch (const std::exception &e) {
      std::cerr << "Discovery: " << utf8::utf8_from_native(e.what()) << std::endl;
    } catch (...) {
      std::cerr << "Discovery: unknown error" << std::endl;
    }
    return std::string();
  };
  discovery_api::agent agent;
  agent.list = [discovery] { return discovery(PB::Discovery::DiscoveryRequestMessage::Request::LIST, "", ""); };
  agent.run = [discovery](const std::string &probe, const std::string &module) {
    return discovery(PB::Discovery::DiscoveryRequestMessage::Request::RUN, probe, module);
  };
  agent.registry = [core](const std::string &request) {
    try {
      PB::Registry::RegistryRequestMessage message;
      PB::Registry::RegistryResponseMessage response;
      if (!message.ParseFromString(request)) return std::string();
      nsclient::core::registry_query_handler handler(core->get_path(), core->get_plugin_manager(), core->get_logger(), message);
      handler.parse(response);
      return response.SerializeAsString();
    } catch (const std::exception &e) {
      std::cerr << "Discovery: could not list the modules: " << utf8::utf8_from_native(e.what()) << std::endl;
    } catch (...) {
      std::cerr << "Discovery: could not list the modules" << std::endl;
    }
    return std::string();
  };
  return agent;
}

int nsclient_core::discovery_client::list(const bool json) {
  const std::string envelope = agent().list();
  std::cout << (json ? discovery_api::list_to_json(envelope, "") : client::render_discovery_list(envelope)) << std::endl;
  return envelope.empty() ? 1 : 0;
}

int nsclient_core::discovery_client::run(const std::string &probe, const std::string &module, const bool json) {
  const std::string envelope = agent().run(probe, module);
  const discovery_api::run_result result = discovery_api::run_to_json(envelope, probe);
  if (json) {
    // The record body on stdout; a refusal is a sentence (or, when several
    // modules answer, the JSON naming them) on stderr, so a script piping
    // stdout into a parser never reads an error as an answer.
    (result.code == 200 ? std::cout : std::cerr) << result.body << std::endl;
  } else if (result.code == 200) {
    std::cout << client::render_discovery_run(envelope, probe) << std::endl;
  } else if (result.code == 409) {
    // Several modules answer: name them, with what to type to pick one.
    PB::Discovery::DiscoveryResponseMessage message;
    message.ParseFromString(envelope);
    std::cerr << "Several modules answer " << probe << ":" << std::endl;
    for (const PB::Discovery::Probe &p : message.payload(0).probes()) {
      std::cerr << "  " << p.instance() << (p.instance() == p.module() ? "" : " (" + p.module() + ")") << std::endl;
    }
    std::cerr << "Name one: nscp discovery --run " << probe << " --module <module>" << std::endl;
  } else {
    std::cerr << result.body << (result.code == 404 ? " (see: nscp discovery --list)" : "") << std::endl;
  }
  return result.code == 200 ? 0 : 1;
}

namespace {
// Neither presence probe could be asked, so nothing about the host was
// looked at: what is suggested then is only what every host is offered.
bool saw_nothing(const discovery_api::suggestions &all) { return all.notes.size() >= 2; }
}  // namespace

int nsclient_core::discovery_client::suggest(const bool json) {
  const discovery_api::suggestions all = discovery_api::suggest(agent());
  const int ret = saw_nothing(all) ? 1 : 0;
  if (json) {
    std::cout << discovery_api::to_json(all) << std::endl;
    return ret;
  }
  std::cout << discovery_api::to_text(all) << std::endl;
  bool pending = false;
  for (const discovery_recommender::recommendation &r : all.found) pending = pending || !r.enabled;
  if (pending) std::cout << "Enable the ones not enabled yet with: nscp discovery --enable-suggested" << std::endl;
  return ret;
}

void nsclient_core::discovery_client::load_suggested(const discovery_api::suggestions &all) {
  for (const discovery_recommender::recommendation &r : all.found) {
    if (r.loaded || loaded_for_run(r.module)) continue;
    if (core_->get_plugin_manager()->load_single_plugin_unstarted(r.module)) loaded_for_run_.insert(r.module);
  }
}

discovery_setup::proposals nsclient_core::discovery_client::proposals(const discovery_api::suggestions &all) {
  load_suggested(all);
  // And the modules that only report facts the checks are worked out from.
  // One this installation does not have (CheckTaskSched off Windows) is not
  // loaded, and its facts are simply not there.
  const discovery_api::modules known = discovery_api::list_modules(agent());
  for (const std::string &module : discovery_setup::fact_modules()) {
    if (known.available.count(module) == 0 || known.loaded.count(module) > 0 || loaded_for_run(module)) continue;
    if (core_->get_plugin_manager()->load_single_plugin_unstarted(module)) loaded_for_run_.insert(module);
  }
  return discovery_setup::gather_proposals(agent(), all);
}

int nsclient_core::discovery_client::suggest_checks(const bool json) {
  const discovery_api::suggestions all = discovery_api::suggest(agent());
  discovery_setup::proposals found = proposals(all);
  if (json) {
    // What could not be looked at for the modules goes for their checks too.
    found.notes.insert(found.notes.begin(), all.notes.begin(), all.notes.end());
    std::cout << discovery_setup::to_json(found) << std::endl;
    return saw_nothing(all) ? 1 : 0;
  }
  for (const std::string &note : all.notes) std::cerr << "Could not look at all of the host: " << note << std::endl;
  std::cout << discovery_setup::to_text(found) << std::endl;
  if (!found.found.empty()) std::cout << "Add them with: nscp setup --target <monitoring system>" << std::endl;
  return saw_nothing(all) ? 1 : 0;
}

int nsclient_core::discovery_client::enable_suggested() {
  const discovery_api::suggestions all = discovery_api::suggest(agent());
  for (const std::string &note : all.notes) std::cerr << "Could not look at all of the host: " << note << std::endl;
  const int ret = saw_nothing(all) ? 1 : 0;
  const settings::instance_ptr settings = settings_manager::get_core()->get();
  std::vector<discovery_recommender::recommendation> enabled;
  for (const discovery_recommender::recommendation &r : all.found) {
    if (r.enabled) {
      std::cout << r.module << ": already enabled" << std::endl;
      continue;
    }
    // Loaded by the configuration without a key of its own name: enabled
    // under an alias (`sys = CheckSystem`). The one module that can be loaded
    // without the configuration saying so is the one this run loaded itself.
    if (r.loaded && !loaded_for_run(r.module)) {
      std::cout << r.module << ": already enabled (under another name)" << std::endl;
      continue;
    }
    // A key that is there and does not enable the module is someone's
    // decision (`CheckSystem = disabled`): say so and leave it.
    const std::string current = settings->get_string(MAIN_MODULES_SECTION, r.module, "");
    if (!current.empty()) {
      std::cout << r.module << ": left alone, the configuration says \"" << r.module << " = " << current << "\"" << std::endl;
      continue;
    }
    settings->set_string(MAIN_MODULES_SECTION, r.module, "enabled");
    enabled.push_back(r);
  }
  if (enabled.empty()) {
    std::cout << "Nothing to enable." << std::endl;
    return ret;
  }
  // Nothing is reported as enabled until it is on disk.
  try {
    settings->save(false);
  } catch (const std::exception &e) {
    std::cerr << "Could not save the configuration, so nothing was enabled: " << utf8::utf8_from_native(e.what()) << std::endl;
    return 1;
  } catch (...) {
    std::cerr << "Could not save the configuration, so nothing was enabled." << std::endl;
    return 1;
  }
  for (const discovery_recommender::recommendation &r : enabled) std::cout << r.module << ": enabled. " << r.evidence << std::endl;
  std::cout << "Enabled " << enabled.size() << (enabled.size() == 1 ? " module" : " modules") << ". Restart the service for it to load "
            << (enabled.size() == 1 ? "it." : "them.") << std::endl;
  return ret;
}
