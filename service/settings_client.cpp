// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "settings_client.hpp"

#include <config.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <nscp/layout_migration.hpp>
#include <nscp/path_defaults.hpp>
#include <settings/pending_config.hpp>

#include "../libs/settings_manager/settings_manager_impl.h"
#ifdef WIN32
#include <win/acl.hpp>
#include <win/service_account.hpp>
#endif
#include <list>
#ifndef WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

settings::core_lifetime::lease nsclient_core::settings_client::get_core() const { return settings_manager::get_core(); }

nsclient_core::settings_client::settings_client(std::shared_ptr<NSClient> core, bool update_defaults, bool remove_defaults, bool load_all, bool use_samples)
    : started_(false), core_(core), default_(update_defaults), remove_default_(remove_defaults), load_all_(load_all), use_samples_(use_samples) {
  startup();
}

nsclient_core::settings_client::~settings_client() { terminate(); }

void nsclient_core::settings_client::startup() {
  if (started_) return;
  if (!core_->load_configuration_1()) {
    std::cout << "boot::init::1 failed" << std::endl;
    return;
  }
  if (!core_->load_configuration_2(true)) {
    std::cout << "boot::init::2 failed" << std::endl;
    return;
  }
  if (load_all_) core_->boot_load_all_plugin_files();

  if (!core_->boot_load_active_plugins()) {
    std::cout << "boot::load_all_plugins failed!" << std::endl;
    return;
  }
  if (!core_->boot_start_plugins(false)) {
    std::cout << "boot::start_plugins failed!" << std::endl;
    return;
  }
  if (default_) {
    get_core()->update_defaults(use_samples_);
  }
  if (remove_default_) {
    std::cout << "Removing default values" << std::endl;
    get_core()->remove_defaults();
  }
  started_ = true;
}

std::string nsclient_core::settings_client::expand_context(const std::string &key) const { return get_core()->expand_context(key); }
void nsclient_core::settings_client::terminate() {
  if (!started_) return;
  core_->stop_nsclient();
  started_ = false;
}

int nsclient_core::settings_client::migrate_from(std::string src) {
  try {
    debug_msg(__FILE__, __LINE__, "Migrating from: " + expand_context(src));
    // Handed over as written: create_instance expands what it opens itself.
    get_core()->migrate_from("master", src);
    return 1;
  } catch (settings::settings_exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to initialize settings: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }
  return -1;
}
int nsclient_core::settings_client::migrate_to(std::string target) {
  try {
    debug_msg(__FILE__, __LINE__, "Migrating to: " + expand_context(target));
    // Handed over as written, like --switch: migrate_to ends in set_primary,
    // which writes the context to boot.ini, and a host name placeholder the
    // operator typed is a template for the whole fleet - expanding it first
    // would store this host's name instead (issue #458). create_instance
    // expands what it opens itself.
    get_core()->migrate_to("master", target);
    return 1;
  } catch (const settings::settings_exception &e) {
    error_msg(e.file(), e.line(), "Failed to initialize settings: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }
  return -1;
}

int nsclient_core::settings_client::migrate_layout(const std::string &mode, const bool dry_run) {
  try {
    if (!nscp::paths::is_known_layout(mode)) {
      error_msg(__FILE__, __LINE__, "Unknown layout '" + mode + "'. Use 'modern' or 'legacy'.");
      return -1;
    }
    const nscp::paths::layout target_layout = nscp::paths::parse_layout(mode);
    const nscp::paths::layout current_layout = core_->get_path()->get_layout();

    // Resolve the source with the layout that is in force *now*, and the
    // destination by asking what the other layout would answer. Doing it in
    // that order is what makes this work while the agent is still configured
    // the old way.
    const std::string from = core_->get_path()->expand_path("${shared-path}");
    core_->get_path()->set_layout(target_layout);
    const std::string to = core_->get_path()->expand_path("${shared-path}");
    core_->get_path()->set_layout(current_layout);

    if (from == to) {
#ifdef WIN32
      // Run again after the service was given an account of its own: say so if
      // the folder shuts it out.
      if (target_layout == nscp::paths::layout::modern) {
        const nsclient::service_account::identity service = nsclient::service_account::resolve();
        if (service.type == nsclient::service_account::identity::kind::account) {
          const std::string warning = nsclient::service_account::access_warning(service, {to}, true);
          if (!warning.empty()) error_msg(__FILE__, __LINE__, "WARNING: " + warning);
        }
      }
#endif
      std::cout << "Already using the " << nscp::paths::layout_name(target_layout) << " layout (" << from << "); nothing to do." << std::endl;
      return 1;
    }
    // Starting this command opened the store, and a file that is open cannot be
    // moved on Windows: only somebody else's use of it is to stop this.
    core_->get_storage_manager()->close();
    std::cout << (dry_run ? "Would migrate" : "Migrating") << " from " << from << std::endl << "                to " << to << std::endl << std::endl;

    const std::string conflict = nscp::paths::find_store_conflict(from, to);
    if (!conflict.empty()) {
      error_msg(__FILE__, __LINE__, "Refusing to migrate: " + conflict + ". Nothing has been moved.");
      return -1;
    }

    // Switching into the modern layout means moving the configuration and the
    // fleet private key into a folder we are about to create and lock down; it
    // must be empty first, or a file already there is silently adopted as the
    // agent's own (round-2 #3). from == to above has already ruled out an
    // already-modern re-run, so reaching here with a modern target is a genuine
    // first switch.
    const nscp::paths::destination_policy policy =
        target_layout == nscp::paths::layout::modern ? nscp::paths::destination_policy::require_pristine : nscp::paths::destination_policy::adopt_existing;

    if (dry_run) {
      const nscp::paths::migration_report plan = nscp::paths::plan_migration(from, to, policy);
      for (const std::string &line : plan.describe()) std::cout << "  " << line << std::endl;
      std::cout << std::endl << "Nothing was changed. Stop the service, re-run without --dry-run to apply, then start it again." << std::endl;
      return plan.ok() ? 1 : -1;
    }

    // The destination has to exist *and* be locked down before any secret is
    // written into it - the configuration holds passwords and the fleet
    // identity is a private key. apply_migration refuses a destination that
    // does not exist for exactly this reason.
    nscp::paths::prepared_destination prepared;
    if (target_layout == nscp::paths::layout::modern) {
      // The source is a live installation with a configuration of its own, so
      // nothing already at the destination is ever adopted here. And the look
      // comes before the lockdown: refusing a populated folder *after*
      // restricting it would leave it looking like one of the agent's own to
      // the installer, which keeps a restricted leftover on a reinstall.
      prepared = nscp::paths::prepare_destination(to, nscp::paths::adoption::never);
      for (const std::string &line : prepared.log) error_msg(__FILE__, __LINE__, line);
      if (!prepared.ok) {
        error_msg(__FILE__, __LINE__, "Refusing to migrate into " + to + ": " + prepared.error);
        error_msg(__FILE__, __LINE__, "Nothing has been moved. Creating and restricting the folder needs an elevated prompt.");
        return -1;
      }
    } else {
      boost::system::error_code ec;
      boost::filesystem::create_directories(to, ec);
      if (ec) {
        error_msg(__FILE__, __LINE__, "Failed to create " + to + ": " + ec.message() + " (try an elevated prompt)");
        return -1;
      }
      prepared.ok = true;
      prepared.policy = nscp::paths::destination_policy::adopt_existing;
    }
#ifdef WIN32
    if (target_layout == nscp::paths::layout::modern) {
      // Locking the destination down can lock *us* out: the DACL grants SYSTEM
      // and Administrators, and a process that is not elevated does not carry
      // the Administrators group in its token. Find that out here, with one
      // sentence, rather than through a wall of "Access is denied" once the
      // move is under way.
      const boost::filesystem::path probe = boost::filesystem::path(to) / ".nscp-migrate-probe";
      boost::system::error_code probe_ec;
      {
        std::ofstream(probe.string().c_str());
      }
      if (!boost::filesystem::exists(probe, probe_ec)) {
        error_msg(__FILE__, __LINE__, "Cannot write to " + to + " after restricting it to SYSTEM and Administrators.");
        error_msg(__FILE__, __LINE__, "Run this from an elevated prompt (\"Run as administrator\"); nothing has been moved.");
        return -1;
      }
      boost::filesystem::remove(probe, probe_ec);
    }
#endif

    const nscp::paths::migration_report report = nscp::paths::apply_prepared_migration(from, to, prepared);
    for (const std::string &line : report.describe()) std::cout << "  " << line << std::endl;
    if (!report.ok()) {
      error_msg(__FILE__, __LINE__, "Migration failed; the configuration has NOT been switched to the new layout.");
      return -1;
    }

    if (!prepared.access_note.empty()) error_msg(__FILE__, __LINE__, "WARNING: " + prepared.access_note);

    // Only now: the switch is what makes the agent look in the new place, so
    // it must not be written until the files are actually there.
    settings_manager::write_boot_ini_key("layout", "mode", nscp::paths::layout_name(target_layout));
    // What is stored while this process shuts down goes where the store is now.
    core_->get_path()->set_layout(target_layout);
    std::cout << std::endl
              << "Switched to the " << nscp::paths::layout_name(target_layout) << " layout." << std::endl
              << "Start the service for it to take effect." << std::endl;
    return 1;
  } catch (const settings::settings_exception &e) {
    error_msg(e.file(), e.line(), "Failed to record the layout in boot.ini: " + utf8::utf8_from_native(e.what()));
  } catch (const std::exception &e) {
    error_msg(__FILE__, __LINE__, std::string("Failed to migrate the layout: ") + e.what());
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }
  return -1;
}
namespace {
// Mask values for keys registered sensitive (add_password / is_sensitive_key)
// so a shared `--list` dump or an accidental `--show` does not spill secrets.
// `--list`/`--show` are local tools, so this is defence-in-depth (the caller
// can still read nsclient.ini), and it keeps CLI output consistent with the
// masking the REST read paths and /diff already apply. Only keys whose module
// registered them sensitive are masked; an unknown backend returns false.
std::string redacted_for_display(settings::settings_core *core, const std::string &path, const std::string &key, const std::string &value) {
  try {
    if (core->is_sensitive_key(path, key)) return "***";
  } catch (...) {
  }
  return value;
}
}  // namespace

void nsclient_core::settings_client::dump_path(std::string root) {
  for (const std::string &path : get_core()->get()->get_sections(root)) {
    if (!root.empty()) {
      dump_path(root + "/" + path);
    } else if (!path.empty()) {
      dump_path(path);
    }
  }
  for (std::string key : get_core()->get()->get_keys(root)) {
    settings::settings_interface::op_string val = get_core()->get()->get_string(root, key);
    if (val) std::cout << root << "." << key << "=" << redacted_for_display(get_core().get(), root, key, val.value()) << std::endl;
  }
}

int nsclient_core::settings_client::generate(std::string target) {
  try {
    auto new_context = expand_context(target);
    if (target == "settings" || target.empty() || get_core()->get()->get_context() == new_context) {
      get_core()->get()->save(true);
    } else {
      get_core()->get()->save_to("master", new_context);
    }
    return 0;
  } catch (settings::settings_exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to initialize settings: " + utf8::utf8_from_native(e.what()));
    return 1;
  } catch (nsclient::core::plugin_exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to load plugins: " + e.reason());
    return 1;
  } catch (std::exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to initialize settings: " + utf8::utf8_from_native(e.what()));
    return 1;
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
    return 1;
  }
}

// The context is handed over unexpanded: set_primary writes it to boot.ini, and
// a host name placeholder the operator typed is a template for the whole fleet,
// not a request to store this host's name (issue #458). set_primary resolves
// the protocol aliases itself.
void nsclient_core::settings_client::switch_context(std::string context) { get_core()->set_primary(context); }

int nsclient_core::settings_client::set(std::string path, std::string key, std::string val) {
  get_core()->get()->set_string(path, key, val);
  get_core()->get()->save(false);
  return 0;
}
void list_settings_context_info(int padding, settings::instance_ptr instance) {
  std::string pad = std::string(padding, ' ');
  std::cout << pad << instance->get_info() << std::endl;
  for (settings::instance_ptr child : instance->get_children()) {
    list_settings_context_info(padding + 2, child);
  }
}

int nsclient_core::settings_client::show(std::string path, std::string key) {
  if (path.empty() && key.empty())
    list_settings_context_info(2, settings_manager::get_settings());
  else {
    settings::settings_interface::op_string val = get_core()->get()->get_string(path, key);
    if (val) std::cout << redacted_for_display(get_core().get(), path, key, val.value());
  }
  return 0;
}
int nsclient_core::settings_client::list(std::string path) {
  try {
    dump_path(path);
  } catch (settings::settings_exception &e) {
    error_msg(__FILE__, __LINE__, "Settings error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }

  return 0;
}
// Exit code 1 when anything is certainly wrong, so a deployment pipeline can
// gate on it. Info lines - sections and keys only a module that is not loaded
// would use - are listed but do not fail the run, unless --load-all loaded
// every module and nothing at all claims them.
int nsclient_core::settings_client::validate() {
  const settings::validation_result problems = get_core()->validate(load_all_);
  const std::size_t warnings = settings::count_warnings(problems);
  std::string source;
  for (const settings::validation_finding &f : problems) {
    if (f.source != source) {
      source = f.source;
      std::cout << source << ":" << std::endl;
    }
    std::cout << "  " << (f.level == settings::validation_finding::severity::warning ? "warning: " : "info:    ") << f.message << std::endl;
  }
  if (problems.empty()) {
    std::cout << "No problems found in " << get_core()->get()->get_context() << std::endl;
  } else {
    std::cout << warnings << " warning(s), " << (problems.size() - warnings) << " info" << std::endl;
  }
  return warnings > 0 ? 1 : 0;
}

int nsclient_core::settings_client::sort() {
  try {
    debug_msg(__FILE__, __LINE__, "Sorting settings store: " + get_core()->get()->get_context());
    get_core()->get()->save_sorted();
    std::cout << "Sorted settings written to: " << get_core()->get()->get_context() << std::endl;
    return 0;
  } catch (settings::settings_exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to sort settings: " + utf8::utf8_from_native(e.what()));
  } catch (std::exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to sort settings: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }
  return 1;
}

int nsclient_core::settings_client::apply_pending(const bool force, const bool dry_run) {
  try {
    const std::string target = get_core()->get()->get_store_file();
    if (target.empty()) {
      std::cerr << "The active settings store (" << get_core()->get()->get_context() << ") is not a file, so there is nothing to install a staged configuration as."
                << std::endl;
      return 1;
    }
    const std::string staged = get_core()->expand_path(settings::pending::default_location());
    boost::system::error_code ec;
    if (!boost::filesystem::exists(settings::pending::fs_path(staged), ec)) {
      std::cout << "Nothing is staged: " << staged << " does not exist." << std::endl;
      return 0;
    }
    const settings::pending::apply_result result = settings::pending::apply(staged, target, force, dry_run);
    // Names only. The values are what the file's permissions keep to root and
    // the service account, and a terminal is neither.
    for (const settings::pending::key_change &change : result.changes) {
      const char *sign = change.what == settings::pending::key_change::kind::added ? "+" : change.what == settings::pending::key_change::kind::removed ? "-" : "~";
      std::cout << "  " << sign << " [" << change.path << "] " << change.key << std::endl;
    }
    if (!result.ok) {
      std::cerr << result.error << std::endl;
      return 1;
    }
    if (result.changes.empty()) std::cout << "The staged configuration changes no key." << std::endl;
    if (dry_run) {
      std::cout << "Nothing was changed (--dry-run). " << staged << " would replace " << target << "." << std::endl;
      return 0;
    }
    std::cout << "Installed " << staged << " as " << target << "." << std::endl;
    std::cout << "Restart the service for it to take effect";
#if defined(__linux__)
    std::cout << ": systemctl restart nsclient";
#endif
    std::cout << std::endl;
    return 0;
  } catch (const std::exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to apply the staged configuration: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }
  return 1;
}

int nsclient_core::settings_client::service_writable(const std::string &mode) {
  if (mode != "on" && mode != "off" && mode != "overlay") {
    std::cerr << "Use --service-writable on, --service-writable overlay or --service-writable off." << std::endl;
    return 1;
  }
#ifdef WIN32
  std::cout << "Nothing to do on Windows: the installer already lets the account the service runs as write its configuration." << std::endl;
  return 0;
#else
  try {
    const std::string file = get_core()->get()->get_store_file();
    if (file.empty()) {
      std::cerr << "The active settings store (" << get_core()->get()->get_context() << ") is not a file." << std::endl;
      return 1;
    }
    struct stat info {};
    if (::stat(file.c_str(), &info) != 0) {
      std::cerr << "Cannot read " << file << ": " << settings::pending::errno_text(errno) << std::endl;
      return 1;
    }
    // Recorded beside the file, because the mode alone does not survive: the
    // packages' post-install scripts set it on every upgrade, and they read
    // this to know which one to set.
    const std::string marker = (boost::filesystem::path(file).parent_path() / settings::pending::service_writable_marker()).string();

    // Leaving the overlay, in either direction: what was saved through it
    // has to move into the file first, or it would stop applying the moment
    // the file no longer names an overlay.
    if (mode != "overlay" && !get_core()->get()->get_overlay_file().empty()) {
      const std::string overlay = get_core()->get()->get_overlay_file();
      const int moved = get_core()->get()->fold_overlay();
      get_core()->get()->remove_key(settings::pending::overlay_section(), settings::pending::overlay_key());
      get_core()->get()->save(false);
      // fold_overlay() wrote the file anew, with the mode it had.
      std::cout << "The overlay " << overlay << " is no longer used; the " << moved << " key(s) it held are in " << file << " now." << std::endl;
    }

    if (mode == "overlay") {
      // The file itself goes back to what the packages install: the point of
      // an overlay is that the agent never writes it.
      if (::chmod(file.c_str(), (info.st_mode & 07777) & ~static_cast<mode_t>(S_IWGRP | S_IWOTH)) != 0) {
        std::cerr << "Cannot change the mode of " << file << ": " << settings::pending::errno_text(errno) << " - run this as root." << std::endl;
        return 1;
      }
      if (::unlink(marker.c_str()) != 0 && errno != ENOENT) {
        std::cerr << "Cannot remove " << marker << ": " << settings::pending::errno_text(errno) << std::endl;
        return 1;
      }
      const std::string location = settings::pending::overlay_default_location();
      if (get_core()->get()->get_overlay_file().empty()) {
        get_core()->get()->set_string(settings::pending::overlay_section(), settings::pending::overlay_key(), location);
        get_core()->get()->save(false);
      }
      std::cout << "Changes made in the web UI or over the REST API are now saved to " << get_core()->expand_path(location) << ", which is laid over " << file
                << ": where both set a key, the overlay wins. " << file << " itself stays as it is." << std::endl;
      std::cout << "That also means anybody who may change settings through the agent decides what it runs after the next restart. Undo with 'nscp settings "
                   "--service-writable off', which moves what the overlay holds into "
                << file << "." << std::endl;
      std::cout << "Restart the service for it to take effect." << std::endl;
      return 0;
    }
    if (mode == "off") {
      if (::chmod(file.c_str(), (info.st_mode & 07777) & ~static_cast<mode_t>(S_IWGRP | S_IWOTH)) != 0) {
        std::cerr << "Cannot change the mode of " << file << ": " << settings::pending::errno_text(errno) << std::endl;
        return 1;
      }
      if (::unlink(marker.c_str()) != 0 && errno != ENOENT) {
        std::cerr << "Cannot remove " << marker << ": " << settings::pending::errno_text(errno) << std::endl;
        return 1;
      }
      std::cout << file << " can no longer be written by the service account. Saving from the web UI now stages the configuration for 'nscp settings "
                   "--apply-pending' instead."
                << std::endl;
      return 0;
    }
    // Which group is the service's: the one that owns its state directory,
    // which is the same question `nscp nrpe make-cert` answers the same way.
    // Not the file's own group - on a host where the package scripts never
    // ran that is root, and handing root's group write access says nothing.
    const std::string state = get_core()->expand_path("${storage-path}");
    struct stat state_info {};
    if (::stat(state.c_str(), &state_info) != 0 || state_info.st_gid == 0) {
      std::cerr << "Cannot tell which group the service account is in: " << state << " is missing or belongs to root's group. Give it to the service account first, "
                   "or set the group and mode of " << file << " by hand (root:<service group>, 0660)."
                << std::endl;
      return 1;
    }
    if (::chown(file.c_str(), info.st_uid, state_info.st_gid) != 0) {
      std::cerr << "Cannot change the group of " << file << ": " << settings::pending::errno_text(errno) << " - run this as root." << std::endl;
      return 1;
    }
    if (::chmod(file.c_str(), ((info.st_mode & 07777) | S_IRGRP | S_IWGRP) & ~static_cast<mode_t>(S_IRWXO)) != 0) {
      std::cerr << "Cannot change the mode of " << file << ": " << settings::pending::errno_text(errno) << std::endl;
      return 1;
    }
    const std::string note = "The NSClient++ service account may write the configuration file in this directory.\n"
                             "Made by 'nscp settings --service-writable on'; the package upgrade scripts read it.\n"
                             "Remove it with 'nscp settings --service-writable off'.\n";
    const std::string error = settings::pending::write_private_file(marker, note);
    if (!error.empty()) {
      std::cerr << file << " is writable by the service account now, but " << marker << " could not be written (" << error
                << "): the next package upgrade will take the write access away again." << std::endl;
      return 1;
    }
    std::cout << file << " can now be written by the service account, so changes made in the web UI or over the REST API can be saved." << std::endl;
    std::cout << "That also means anybody who may change settings through the agent decides what it runs after the next restart. Undo with 'nscp settings "
                 "--service-writable off'."
              << std::endl;
    return 0;
  } catch (const std::exception &e) {
    error_msg(__FILE__, __LINE__, "Failed to change who may write the settings: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    error_msg(__FILE__, __LINE__, "FATAL ERROR IN SETTINGS SUBSYSTEM");
  }
  return 1;
#endif
}

void nsclient_core::settings_client::error_msg(const char *file, const int line, std::string msg) {
  core_->get_logger()->error("client", file, line, msg.c_str());
}
void nsclient_core::settings_client::debug_msg(const char *file, const int line, std::string msg) {
  core_->get_logger()->debug("client", file, line, msg.c_str());
}

void nsclient_core::settings_client::list_settings_info() {
  std::cout << "Current settings instance loaded: " << std::endl;
  list_settings_context_info(2, settings_manager::get_settings());
}
int nsclient_core::settings_client::activate(const std::vector<std::string> &modules) {
  int ret = 0;
  for (const std::string &module : modules) {
    if (!core_->boot_load_single_plugin(module)) {
      std::cerr << "Failed to load module (Wont activate): " << module << std::endl;
      ret = -1;
      continue;
    }
    get_core()->get()->set_string(MAIN_MODULES_SECTION, module, "enabled");
  }
  core_->boot_start_plugins(false);
  if (default_) {
    get_core()->update_defaults(use_samples_);
  }
  get_core()->get()->save(false);
  return ret;
}