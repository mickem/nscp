// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "settings_query_handler.hpp"

#include <boost/json.hpp>
#include <boost/unordered_set.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <settings/pending_config.hpp>
#include <settings/settings_context.hpp>

#include "../libs/settings_manager/settings_manager_impl.h"

namespace json = boost::json;

namespace nsclient {

namespace core {

settings_query_handler::settings_query_handler(std::shared_ptr<core_interface> core, const PB::Settings::SettingsRequestMessage &request)
    : logger_(core->get_logger()), request_(request), core_(core) {}

void settings_query_handler::settings_add_plugin_data(const std::set<unsigned int> &plugins, PB::Settings::Information *info) {
  for (const unsigned int i : plugins) {
    std::string name = core_->get_plugin_cache()->find_plugin_alias(i);
    if (name.substr(0, 21) != "Failed to find plugin") {
      info->add_plugin(name);
    }
  }
}

void settings_query_handler::parse(PB::Settings::SettingsResponseMessage &response) {
  std::string response_string;

  // A request is one caller's change: `nscp web install` sends a dozen
  // updates and a save in one. If one of them is to a key the environment
  // overrides, nothing of the request is stored or saved - found out before
  // the first update rather than at the refused one, which would leave the
  // ones ahead of it applied under an answer that says the command failed.
  std::string refused;
  for (const PB::Settings::SettingsRequestMessage::Request &r : request_.payload()) {
    if (!r.has_update()) continue;
    refused = update_refusal(r.update());
    if (!refused.empty()) break;
  }

  for (const PB::Settings::SettingsRequestMessage::Request &r : request_.payload()) {
    PB::Settings::SettingsResponseMessage::Response *rp = response.add_payload();
    if (!refused.empty() && (r.has_update() || r.has_control())) {
      if (r.has_update())
        rp->mutable_update();
      else
        rp->mutable_control();
      const std::string own = r.has_update() ? update_refusal(r.update()) : "";
      rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
      rp->mutable_result()->set_message(own.empty() ? "Not done, nothing in this request was: " + refused : own);
      continue;
    }
    try {
      if (r.has_inventory()) {
        parse_inventory(r.inventory(), rp);
      } else if (r.has_query()) {
        parse_query(r.query(), rp);
      } else if (r.has_registration()) {
        parse_registration(r.registration(), r.plugin_id(), rp);
      } else if (r.has_update()) {
        parse_update(r.update(), rp);
      } else if (r.has_control()) {
        parse_control(r.control(), rp);
      } else if (r.has_status()) {
        rp->mutable_status()->set_has_changed(settings_manager::get_core()->is_dirty());
        rp->mutable_status()->set_context(settings_manager::get_settings()->get_context());
        rp->mutable_status()->set_type(settings_manager::get_settings()->get_type());
        // Whether a save can work at all, so a client can say so before its
        // user has filled in a page: on a packaged Unix install the agent may
        // read nsclient.ini and not write it.
        const settings::settings_interface::save_status save = settings_manager::get_settings()->get_save_status();
        rp->mutable_status()->set_read_only(!save.writable);
        rp->mutable_status()->set_read_only_file(save.file);
        rp->mutable_status()->set_read_only_reason(save.reason);
        {
          const std::string pending = settings_manager::get_core()->expand_path(settings::pending::default_location());
          boost::system::error_code ec;
          if (boost::filesystem::exists(settings::pending::fs_path(pending), ec)) rp->mutable_status()->set_pending_file(pending);
        }
        // No plugin manager means no reloads either (the unit tests).
        if (const plugin_mgr_instance plugins = core_->get_plugin_manager()) {
          const reload_outcome reload = plugins->get_reload_status()->get();
          rp->mutable_status()->set_reload_generation(static_cast<int64_t>(reload.generation));
          rp->mutable_status()->set_reload_requested(static_cast<int64_t>(reload.requested));
          rp->mutable_status()->set_reload_finished(reload.finished);
          rp->mutable_status()->set_reload_scope(reload.scope);
          rp->mutable_status()->set_reload_failed(!reload.success);
          for (const std::string &module : reload.failed) rp->mutable_status()->add_reload_failed_modules(module);
          for (const std::string &module : reload.raced) rp->mutable_status()->add_reload_raced_modules(module);
        }
        rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
      } else if (r.has_diff()) {
        parse_diff(r.diff(), rp);
      } else if (r.has_validate()) {
        parse_validate(rp);
      } else {
        rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
        rp->mutable_result()->set_message("Settings error: Invalid action");
        LOG_ERROR_CORE_STD("Settings error: Invalid action");
      }
    } catch (settings::settings_exception &e) {
      rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
      rp->mutable_result()->set_message("Settings error: " + utf8::utf8_from_native(e.what()));
      LOG_ERROR_CORE_STD("Settings error: " + utf8::utf8_from_native(e.what()));
    } catch (const std::exception &e) {
      rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
      rp->mutable_result()->set_message("Settings error: " + utf8::utf8_from_native(e.what()));
      LOG_ERROR_CORE_STD("Settings error: " + utf8::utf8_from_native(e.what()));
    } catch (...) {
      rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
      rp->mutable_result()->set_message("Settings error");
      LOG_ERROR_CORE_STD("Settings error");
    }
  }
}

void settings_query_handler::parse_inventory(const PB::Settings::SettingsRequestMessage::Request::Inventory &q,
                                             PB::Settings::SettingsResponseMessage::Response *rp) {
  boost::optional<unsigned int> plugin_id;
  if (!q.plugin().empty()) {
    plugin_id = core_->get_plugin_cache()->find_plugin(q.plugin());
  }
  if (!q.node().key().empty()) {
    t.start("fetching key");
    auto desc = settings_manager::get_core()->get_registered_key(q.node().path(), q.node().key()).get_value_or(settings::settings_core::key_description());
    t.end();
    PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
    rpp->mutable_node()->CopyFrom(q.node());
    rpp->mutable_info()->set_type(desc.type);
    rpp->mutable_info()->set_title(desc.title);
    rpp->mutable_info()->set_description(desc.description);
    report_override(q.node().path(), q.node().key(), rpp->mutable_info());
  } else {
    bool fetch_samples = q.fetch_samples();
    if (q.recursive_fetch()) {
      std::string base_path;
      if (!q.node().path().empty()) base_path = q.node().path();
      t.start("fetching paths");
      std::list<std::string> list = settings_manager::get_core()->get_reg_sections(base_path, fetch_samples);
      t.end();
      for (const std::string &path : list) {
        if (q.fetch_keys()) {
          t.start("fetching keys");
          std::list<std::string> klist = settings_manager::get_core()->get_reg_keys(path, fetch_samples);
          t.end();
          boost::unordered_set<std::string> cache;
          for (const std::string &key : klist) {
            settings::settings_core::key_description desc =
                settings_manager::get_core()->get_registered_key(path, key).get_value_or(settings::settings_core::key_description());
            if (plugin_id && !desc.has_plugin(plugin_id.value())) continue;
            PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
            cache.emplace(key);
            rpp->mutable_node()->set_path(path);
            rpp->mutable_node()->set_key(key);
            rpp->mutable_info()->set_type(desc.type);
            rpp->mutable_info()->set_title(desc.title);
            rpp->mutable_info()->set_description(desc.description);
            rpp->mutable_info()->set_advanced(desc.advanced);
            rpp->mutable_info()->set_sample(desc.is_sample);
            rpp->mutable_info()->set_default_value(redact_default(path, key, desc.default_value, q.redact_sensitive()));
            settings::settings_interface::op_string val = settings_manager::get_settings()->get_string(path, key);
            if (val) rpp->mutable_node()->set_value(redact_value(path, key, val.value(), q.redact_sensitive()));
            report_override(path, key, rpp->mutable_info());
            settings_add_plugin_data(desc.plugins, rpp->mutable_info());
          }
          if (!plugin_id) {
            t.start("fetching more keys");
            klist = settings_manager::get_settings()->get_keys(path);
            t.end();
            for (const std::string &key : klist) {
              if (cache.find(key) == cache.end()) {
                PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
                rpp->mutable_node()->set_path(path);
                rpp->mutable_node()->set_key(key);
                rpp->mutable_info()->set_type("");
                rpp->mutable_info()->set_advanced(true);
                rpp->mutable_info()->set_sample(false);
                rpp->mutable_info()->set_default_value("");
                settings::settings_interface::op_string val = settings_manager::get_settings()->get_string(path, key);
                if (val) rpp->mutable_node()->set_value(redact_value(path, key, val.value(), q.redact_sensitive()));
                report_override(path, key, rpp->mutable_info());
              }
            }
          }
        }
        if (q.fetch_paths()) {
          t.start("fetching path");
          settings::settings_core::path_description desc = settings_manager::get_core()->get_registered_path(path);
          t.end();
          PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
          rpp->mutable_node()->set_path(path);
          rpp->mutable_info()->set_type("folder");
          rpp->mutable_info()->set_title(desc.title);
          rpp->mutable_info()->set_description(desc.description);
          rpp->mutable_info()->set_advanced(desc.advanced);
          rpp->mutable_info()->set_sample(desc.is_sample);
          rpp->mutable_info()->set_subkey(desc.subkey.is_subkey);
          settings_add_plugin_data(desc.plugins, rpp->mutable_info());
        }
      }
    } else {
      std::string path = q.node().path();
      if (q.fetch_keys()) {
        t.start("fetching keys");
        std::list<std::string> list = settings_manager::get_core()->get_reg_keys(path, fetch_samples);
        t.end();
        boost::unordered_set<std::string> cache;
        for (const std::string &key : list) {
          t.start("fetching keys");
          settings::settings_core::key_description desc =
              settings_manager::get_core()->get_registered_key(path, key).get_value_or(settings::settings_core::key_description());
          if (plugin_id && !desc.has_plugin(plugin_id.value())) continue;
          t.end();
          PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
          cache.emplace(key);
          rpp->mutable_node()->set_path(path);
          rpp->mutable_node()->set_key(key);
          rpp->mutable_info()->set_type(desc.type);
          rpp->mutable_info()->set_title(desc.title);
          rpp->mutable_info()->set_description(desc.description);
          rpp->mutable_info()->set_advanced(desc.advanced);
          rpp->mutable_info()->set_sample(desc.is_sample);
          rpp->mutable_info()->set_default_value(redact_default(path, key, desc.default_value, q.redact_sensitive()));
          try {
            rpp->mutable_node()->set_value(redact_value(path, key, settings_manager::get_settings()->get_string(path, key, ""), q.redact_sensitive()));
          } catch (settings::settings_exception &) {
          }
          report_override(path, key, rpp->mutable_info());
          settings_add_plugin_data(desc.plugins, rpp->mutable_info());
        }
        if (!plugin_id) {
          t.start("fetching more keys");
          list = settings_manager::get_settings()->get_keys(path);
          t.end();
          for (const std::string &key : list) {
            if (cache.find(key) == cache.end()) {
              PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
              rpp->mutable_node()->set_path(path);
              rpp->mutable_node()->set_key(key);
              rpp->mutable_info()->set_type("");
              rpp->mutable_info()->set_advanced(true);
              rpp->mutable_info()->set_sample(false);
              settings::settings_interface::op_string val = settings_manager::get_settings()->get_string(path, key);
              if (val) rpp->mutable_node()->set_value(redact_value(path, key, val.value(), q.redact_sensitive()));
              report_override(path, key, rpp->mutable_info());
            }
          }
        }
      }
      if (q.fetch_paths()) {
        t.start("fetching paths");
        settings::settings_core::path_description desc = settings_manager::get_core()->get_registered_path(path);
        t.end();
        PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
        rpp->mutable_node()->set_path(path);
        rpp->mutable_info()->set_type("folder");
        rpp->mutable_info()->set_title(desc.title);
        rpp->mutable_info()->set_description(desc.description);
        rpp->mutable_info()->set_advanced(desc.advanced);
        rpp->mutable_info()->set_sample(desc.is_sample);
        settings_add_plugin_data(desc.plugins, rpp->mutable_info());
      }
    }
    if (q.fetch_templates()) {
      t.start("fetching templates");
      for (const settings::settings_core::tpl_description &desc : settings_manager::get_core()->get_registered_templates()) {
        PB::Settings::SettingsResponseMessage::Response::Inventory *rpp = rp->add_inventory();
        rpp->mutable_node()->set_path(desc.path);
        rpp->mutable_info()->set_type("template");
        rpp->mutable_info()->set_title(desc.title);
        rpp->mutable_info()->set_is_template(true);
        rpp->mutable_node()->set_value(desc.data);
        rpp->mutable_info()->add_plugin(core_->get_plugin_cache()->find_plugin_alias(desc.plugin_id));
      }
      t.end();
    }
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
  }
}

std::string settings_query_handler::redact_value(const std::string &path, const std::string &key, const std::string &value, bool redact) {
  if (!redact || value.empty() || key.empty()) return value;
  try {
    if (settings_manager::get_core()->is_sensitive_key(path, key)) return "***";
  } catch (...) {
  }
  return value;
}

// The name of the variable, never its value: the value is reported as the
// key's value, through the same redaction as one read from the store.
void settings_query_handler::report_override(const std::string &path, const std::string &key, PB::Settings::Information *info) {
  try {
    if (const boost::optional<settings::env_override> env = settings_manager::get_core()->get_env_override(path, key))
      info->set_overridden_by(env.value().variable);
  } catch (...) {
  }
}

// A registered default is told to anyone who may read the key descriptions,
// so it is masked on the same terms as the value: WEBServer registered the
// admin user's password with the stored hash as its default, and the
// descriptions gave it out beside a value of "***". Blanked rather than
// starred: a default is what a client offers to write back, and "***" is not
// one. The registry keeps the default, which --add-defaults writes from.
std::string settings_query_handler::redact_default(const std::string &path, const std::string &key, const std::string &value, bool redact) {
  return redact_value(path, key, value, redact) == value ? value : std::string();
}

void settings_query_handler::recurse_find(PB::Settings::SettingsResponseMessage::Response::Query *rpp, const std::string base_path, bool recurse,
                                          bool fetch_keys, bool redact) {
  std::string path = base_path;
  if (base_path.size() > 1 && base_path[base_path.size() - 1] == '/') {
    path = base_path.substr(0, base_path.size() - 1);
  }
  for (const std::string &child : settings_manager::get_settings()->get_sections(path)) {
    std::string child_path = settings::join_path(path, child);
    if (!fetch_keys) {
      PB::Settings::Node *node = rpp->add_nodes();
      node->set_path(child_path);
    }
    if (recurse) {
      recurse_find(rpp, child_path, true, fetch_keys, redact);
    }
  }
  if (fetch_keys) {
    for (const std::string &key : settings_manager::get_settings()->get_keys(path)) {
      PB::Settings::Node *node = rpp->add_nodes();
      node->set_path(path);
      node->set_key(key);
      node->set_value(redact_value(path, key, settings_manager::get_settings()->get_string(path, key, ""), redact));
    }
  }
}

void settings_query_handler::parse_query(const PB::Settings::SettingsRequestMessage::Request::Query &q, PB::Settings::SettingsResponseMessage::Response *rp) {
  PB::Settings::SettingsResponseMessage::Response::Query *rpp = rp->mutable_query();
  rpp->mutable_node()->CopyFrom(q.node());
  if (!q.node().key().empty()) {
    std::string def = q.default_value().empty() ? "" : q.default_value();
    rpp->mutable_node()->set_value(
        redact_value(q.node().path(), q.node().key(), settings_manager::get_settings()->get_string(q.node().path(), q.node().key(), def), q.redact_sensitive()));
  } else {
    recurse_find(rpp, q.node().path(), q.recursive(), q.include_keys(), q.redact_sensitive());
  }
  rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
}

void settings_query_handler::parse_registration(const PB::Settings::SettingsRequestMessage::Request::Registration &q, int plugin_id,
                                                PB::Settings::SettingsResponseMessage::Response *rp) {
  rp->mutable_registration();
  if (!q.fields().empty()) {
    json::object node;

    try {
      auto value = json::parse(q.fields());
      if (value.is_object()) node = value.as_object();
    } catch (const std::exception &e) {
      LOG_ERROR_CORE(std::string("Failed to process fields for ") + e.what() + " when parsing " + q.fields());
    } catch (...) {
      LOG_ERROR_CORE("Failed to process fields for ");
    }

    node.insert(json::object::value_type("plugin", plugin_id));
    node.insert(json::object::value_type("path", q.node().path()));
    node.insert(json::object::value_type("title", q.info().title()));
    node.insert(json::object::value_type("icon", q.info().icon()));
    node.insert(json::object::value_type("description", q.info().description()));

    // node.insert(json::object::value_type("fields", value));
    std::string tplData = json::serialize(node);
    settings_manager::get_core()->register_tpl(plugin_id, q.node().path(), q.info().title(), tplData);
  } else if (q.info().user_keys()) {
    // Carries no description of its own: it must not overwrite the one the
    // path was registered with.
    settings_manager::get_core()->register_user_keys(plugin_id, q.node().path());
  } else if (!q.node().key().empty()) {
    settings_manager::get_core()->register_key(plugin_id, q.node().path(), q.node().key(), q.info().type(), q.info().title(), q.info().description(),
                                               q.info().default_value(), q.info().advanced(), q.info().sample());
    if (q.info().is_sensitive()) {
      settings_manager::get_core()->add_sensitive_key(plugin_id, q.node().path(), q.node().key());
    }
  } else {
    if (q.info().subkey()) {
      settings_manager::get_core()->register_subkey(plugin_id, q.node().path(), q.info().title(), q.info().description(), q.info().advanced(),
                                                    q.info().sample());
      if (q.info().is_sensitive()) {
        LOG_ERROR_CORE("Sub-key cannot be sensitive: " + q.node().path());
      }
    } else {
      settings_manager::get_core()->register_path(plugin_id, q.node().path(), q.info().title(), q.info().description(), q.info().advanced(), q.info().sample());
      if (q.info().is_sensitive()) {
        LOG_ERROR_CORE("Paths cannot be sensitive: " + q.node().path());
      }
    }
  }
  rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
}

// Why an update cannot be made, or nothing when it can.
//
// A key the environment overrides reads as the variable says whatever the
// store holds, so a write to it would be accepted, saved and change nothing.
// Refused instead, by name, so whoever asked learns where the value comes
// from - and never by value. Removing the stored value is still allowed: that
// is how a value left in the file from before the variable was set is cleaned
// out, and it changes nothing that is read either.
std::string settings_query_handler::update_refusal(const PB::Settings::SettingsRequestMessage::Request::Update &p) {
  const bool stores_value = !p.node().key().empty() && (!p.node().value().empty() || p.store_empty());
  if (!stores_value) return "";
  const boost::optional<settings::env_override> env = settings_manager::get_core()->get_env_override(p.node().path(), p.node().key());
  if (!env) return "";
  return "Cannot change " + settings::key_to_string(p.node().path(), p.node().key()) + ": it is set by the environment variable " + env.value().variable +
         ", which overrides the stored value. Change or remove the variable and restart the agent.";
}

void settings_query_handler::parse_update(const PB::Settings::SettingsRequestMessage::Request::Update &p, PB::Settings::SettingsResponseMessage::Response *rp) {
  rp->mutable_update();
  // An empty value is a removal unless the sender asked for it to be stored
  // (store_empty): without the flag, settings_proxy::set_string(path, key, "")
  // deleted the key instead of clearing it.
  if (!p.node().value().empty() || (p.store_empty() && !p.node().key().empty())) {
    settings_manager::get_settings()->set_string(p.node().path(), p.node().key(), p.node().value());
  } else if (!p.node().key().empty()) {
    settings_manager::get_settings()->remove_key(p.node().path(), p.node().key());
  } else {
    settings_manager::get_settings()->remove_path(p.node().path());
  }
  rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
}
// Save the active store, or - when the agent may not write it - stage what
// would have been saved where the agent can write, and say how to install it.
//
// Asked first rather than found out from the failure, which leaves the
// pending changes half handed to the store.
//
// @return false when nothing was saved; the response then says why
bool settings_query_handler::save_or_stage(PB::Settings::SettingsResponseMessage::Response *rp) {
  const auto store = settings_manager::get_settings();
  const settings::settings_interface::save_status status = store->get_save_status();
  if (status.writable) {
    // Removes what this process staged before, which the file has now
    // overtaken (INISettings::save).
    store->save(false);
    return true;
  }
  // A change to a key that an include defines lives in the include, which
  // the agent may well own (fleet.ini). It is in no staged file, so it is
  // saved where it is - or named, when that cannot be done either.
  std::string includes_message;
  bool includes_saved = true;
  try {
    for (const std::string &include : store->save_changed_includes()) {
      includes_saved = false;
      includes_message += " The changes to " + include + " could not be saved either, and are not in the staged configuration.";
    }
  } catch (const std::exception &e) {
    includes_saved = false;
    includes_message += " Saving the included files failed: " + utf8::utf8_from_native(e.what()) + ".";
  }
  // Nothing of this store's own to save: the read-only file is not in the
  // way of anything, and a staged copy of it would change no key.
  if (!store->has_own_changes()) {
    if (includes_saved) return true;
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    rp->mutable_result()->set_message("Not everything was saved." + includes_message);
    return false;
  }
  PB::Settings::SettingsResponseMessage::Response::Control *control = rp->mutable_control();
  control->set_read_only(true);
  control->set_file(status.file);
  control->set_reason(status.reason);
  std::string message = "The agent may not write " + status.file + " (" + status.reason + "), so the changes to it were not saved." + includes_message;
  const std::string pending = settings_manager::get_core()->expand_path(settings::pending::default_location());
  try {
    if (store->save_pending_to(pending)) {
      control->set_pending_file(pending);
      message += " The configuration was written to " + pending +
                 " instead: run 'nscp settings --apply-pending' as an administrator to install it, then restart the service. To let the agent save its "
                 "own configuration from now on, run 'nscp settings --service-writable on'.";
    }
  } catch (const std::exception &e) {
    message += " Staging it failed as well: " + utf8::utf8_from_native(e.what());
  }
  rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  rp->mutable_result()->set_message(message);
  return false;
}

void settings_query_handler::parse_control(const PB::Settings::SettingsRequestMessage::Request::Control &p,
                                           PB::Settings::SettingsResponseMessage::Response *rp) {
  rp->mutable_control();
  // SAVE only, and deliberately not LOAD.
  //
  // A SAVE names where this host's configuration is written, and nsclient.ini
  // holds the NRPE and NSCA keys, the WEB password and every module's
  // credentials. Letting the context name a remote store would publish exactly
  // the values GET /api/v2/settings redacts, to a host the caller picked.
  //
  // A LOAD reads a configuration in, and refusing a remote source there would
  // take away the CLI and installer's import for no gain: this request is behind
  // settings.put, and a caller with settings.put can already write [/modules]
  // and [/settings/external scripts] and reload. Whether a remote source may be
  // plain http is settled in settings_http's cache_remote_file (notice 280),
  // which is the part that is not a capability the caller already has.
  //
  // The core enforces the same target rule (settings::is_local_context is shared
  // with it); it is checked here too so the refusal carries STATUS_ERROR and
  // this message rather than arriving as a generic settings exception.
  if (p.command() == PB::Settings::Command::SAVE && !p.context().empty() && !settings::is_local_context(p.context())) {
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    rp->mutable_result()->set_message(
        "Refusing to save settings to a remote store: that would send this host's configuration, credentials included, to whatever the context names. Save "
        "to a local store; a remote settings source belongs in boot.ini.");
    return;
  }
  if (p.command() == PB::Settings::Command::LOAD) {
    if (!p.context().empty())
      settings_manager::get_core()->migrate_from("master", p.context());
    else
      settings_manager::get_settings()->load();
    settings_manager::get_settings()->reload();
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
  } else if (p.command() == PB::Settings::Command::SAVE) {
    if (!p.context().empty())
      settings_manager::get_core()->migrate_to("master", p.context());
    else if (!save_or_stage(rp))
      return;
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
  } else {
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    rp->mutable_result()->set_message("Unknown command");
  }
}

namespace {
PB::Settings::SettingsResponseMessage::Response::Diff::ChangeType to_pb_change_type(settings::settings_interface::change_entry::change_kind k) {
  switch (k) {
    case settings::settings_interface::change_entry::change_kind::added:
      return PB::Settings::SettingsResponseMessage::Response::Diff::ADDED;
    case settings::settings_interface::change_entry::change_kind::removed:
      return PB::Settings::SettingsResponseMessage::Response::Diff::REMOVED;
    case settings::settings_interface::change_entry::change_kind::path_added:
      return PB::Settings::SettingsResponseMessage::Response::Diff::PATH_ADDED;
    case settings::settings_interface::change_entry::change_kind::path_removed:
      return PB::Settings::SettingsResponseMessage::Response::Diff::PATH_REMOVED;
    case settings::settings_interface::change_entry::change_kind::modified:
    default:
      return PB::Settings::SettingsResponseMessage::Response::Diff::MODIFIED;
  }
}

bool path_matches(const std::string &path, const std::string &filter, bool recursive) {
  if (filter.empty()) return true;
  if (recursive) {
    return path == filter ||
           (path.size() > filter.size() && path.compare(0, filter.size(), filter) == 0 && (path[filter.size()] == '/' || filter.back() == '/'));
  }
  return path == filter;
}
}  // namespace

void settings_query_handler::parse_diff(const PB::Settings::SettingsRequestMessage::Request::Diff &q, PB::Settings::SettingsResponseMessage::Response *rp) {
  PB::Settings::SettingsResponseMessage::Response::Diff *diff = rp->mutable_diff();
  const std::string filter_path = q.node().path();
  const bool recursive = q.recursive();
  try {
    settings::settings_interface::change_list changes = settings_manager::get_settings()->get_changes();
    for (const settings::settings_interface::change_entry &c : changes) {
      if (!path_matches(c.path, filter_path, recursive)) continue;
      auto *entry = diff->add_entries();
      entry->set_path(c.path);
      entry->set_key(c.key);
      entry->set_change_type(to_pb_change_type(c.kind));

      bool sensitive = false;
      if (!c.key.empty()) {
        try {
          sensitive = settings_manager::get_core()->is_sensitive_key(c.path, c.key);
        } catch (...) {
          sensitive = false;
        }
      }
      entry->set_is_sensitive(sensitive);
      if (sensitive) {
        if (!c.old_value.empty()) entry->set_old_value("***");
        if (!c.new_value.empty()) entry->set_new_value("***");
      } else {
        entry->set_old_value(c.old_value);
        entry->set_new_value(c.new_value);
      }
    }
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
  } catch (const settings::settings_exception &e) {
    rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    rp->mutable_result()->set_message("Settings diff error: " + utf8::utf8_from_native(e.what()));
    LOG_ERROR_CORE_STD("Settings diff error: " + utf8::utf8_from_native(e.what()));
  }
}

namespace {
PB::Settings::SettingsResponseMessage::Response::Validate::Kind to_pb_kind(const settings::validation_finding::kind k) {
  typedef PB::Settings::SettingsResponseMessage::Response::Validate pb;
  switch (k) {
    case settings::validation_finding::kind::orphan_key:
      return pb::ORPHAN_KEY;
    case settings::validation_finding::kind::relative_path:
      return pb::RELATIVE_PATH;
    case settings::validation_finding::kind::unknown_path:
      return pb::UNKNOWN_PATH;
    case settings::validation_finding::kind::unknown_key:
      return pb::UNKNOWN_KEY;
    case settings::validation_finding::kind::unused_path:
      return pb::UNUSED_PATH;
    case settings::validation_finding::kind::unused_key:
    default:
      return pb::UNUSED_KEY;
  }
}
}  // namespace

// Errors go to the outer handler in parse(), like every other action here.
// The validate sub-message is only created once validate() has returned: a
// response carrying it reads as a finished report, and an exception (a lock
// timeout, an include that cannot be read) must not pass for a clean one.
void settings_query_handler::parse_validate(PB::Settings::SettingsResponseMessage::Response *rp) {
  const settings::validation_result problems = settings_manager::get_core()->validate();
  PB::Settings::SettingsResponseMessage::Response::Validate *validate = rp->mutable_validate();
  for (const settings::validation_finding &f : problems) {
    auto *finding = validate->add_findings();
    finding->set_kind(to_pb_kind(f.type));
    finding->set_severity(f.level == settings::validation_finding::severity::warning ? PB::Settings::SettingsResponseMessage::Response::Validate::WARNING
                                                                                     : PB::Settings::SettingsResponseMessage::Response::Validate::INFO);
    finding->set_source(f.source);
    finding->set_path(f.path);
    finding->set_key(f.key);
    finding->set_suggestion(f.suggestion);
    finding->set_message(f.message);
  }
  rp->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
}

}  // namespace core
}  // namespace nsclient
