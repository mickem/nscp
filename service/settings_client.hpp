// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once
#include <settings/core_lifetime.hpp>
#include <settings/settings_core.hpp>
#include <string>
#include <vector>

#include "NSClient++.h"

namespace nsclient_core {
class settings_client {
  bool started_;
  std::shared_ptr<NSClient> core_;
  bool default_;
  bool remove_default_;
  bool load_all_;
  bool use_samples_;

  settings::core_lifetime::lease get_core() const;

 public:
  settings_client(std::shared_ptr<NSClient> core, bool update_defaults, bool remove_defaults, bool load_all, bool use_samples);

  ~settings_client();

  void startup();

  void terminate();

  int migrate_from(std::string src);
  int migrate_to(std::string target);
  // Move this installation's writable state to the folder the named layout
  // uses, then record the choice in boot.ini. `dry_run` prints the plan and
  // changes nothing. See include/nscp/layout_migration.hpp - the mover itself
  // is core-free so the installer can call it too.
  int migrate_layout(const std::string& mode, bool dry_run);

  void dump_path(std::string root);

  int generate(std::string target);

  void switch_context(std::string context);
  std::string expand_context(const std::string& key) const;

  int set(std::string path, std::string key, std::string val);
  int show(std::string path, std::string key);
  int list(std::string path);
  int validate();
  int sort();
  // Install the configuration a save staged because the agent may not write
  // its own (settings/pending_config.hpp). Run by whoever may: root.
  int apply_pending(bool force, bool dry_run);
  // Let the service account write the configuration file ("on"), give it an
  // overlay file of its own to save to instead ("overlay"), or take either
  // away again ("off"). Unix only; "on" is recorded beside the file so that
  // a package upgrade keeps it, "overlay" in the file itself.
  int service_writable(const std::string& mode);
  void error_msg(const char* file, const int line, std::string msg);
  void debug_msg(const char* file, const int line, std::string msg);

  void list_settings_info();
  int activate(const std::vector<std::string>& modules);
};
}  // namespace nsclient_core