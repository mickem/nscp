// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <cstddef>
#include <cstdint>
#include <nscapi/protobuf/storage.hpp>
#include <string>
#include <utility>
#include <vector>

namespace nsclient {
namespace core {

// The store as `nscp storage` sees it: every owner's entries, with their
// metadata, to list, export, import, delete, move and prune. Kept apart from
// storage_backend, which is what modules reach through the storage API, so the
// request path does not grow with it; both backends implement both.
//
// Nothing here is reachable from a module, the REST API or NRPE: the only
// caller is the `nscp storage` command, run locally by whoever can open the
// data directory.
//
// Owners are named by module (plugin) and alias, as the SQLite store keeps
// them. plugin "" means "only the name is known": an owner imported from an
// older agent's nsclient.db that no module has adopted yet (alias = that
// name), or, when alias is "" too, the legacy owner of a pre-version-2 file.
// The file store only ever kept that one name, so it reports every owner that
// way (see storage_selection::matches).

// Which entries an operation is about. Each part that is set must match; an
// unset part matches anything. A part set to "" matches "" only.
struct storage_selection {
  boost::optional<std::string> plugin;
  boost::optional<std::string> alias;
  boost::optional<std::string> context;
  boost::optional<std::string> key;

  bool empty() const { return !plugin && !alias && !context && !key; }
  bool has_owner() const { return plugin || alias; }

  // Whether an owner known as (plugin, alias) is selected.
  //
  // by_name: the store only knows owners by one name (the file store), which
  // it reports as plugin "" and alias = the name. The name is the alias, or
  // the module name when there is no alias, so a selection names one too:
  // --alias when it is given and not empty, else --plugin.
  bool matches_owner(const std::string &owner_plugin, const std::string &owner_alias, bool by_name) const;
  bool matches(const std::string &owner_plugin, const std::string &owner_alias, const std::string &entry_context, const std::string &entry_key,
               bool by_name) const;
};

// One entry with its owner. entry carries context, key, value, the flags,
// lifetime and TTL, and the times (0 = not recorded, or for last_read never);
// expires is filled in for a transient entry.
struct storage_record {
  std::string plugin;
  std::string alias;
  PB::Storage::Storage_Entry entry;
  // Only ever true when the caller asked for expired entries too.
  bool expired = false;
};
typedef std::vector<storage_record> record_list;

// What happens when an entry is moved or imported onto a key that already
// holds one (an entry that has not expired; an expired one is gone and is
// simply replaced).
enum class conflict_policy {
  // Nothing is changed at all; the conflicts are reported.
  refuse,
  // The entry already there stays; the one that would have replaced it is
  // dropped (rename) or not imported (import).
  keep_target,
  // The entry already there is replaced.
  replace_target
};

// Move the selected entries to another owner, context or key (`nscp storage
// rename`). Each target part that is not set stays what it was. The
// selection must name exactly one owner.
struct storage_move {
  storage_selection from;
  boost::optional<std::string> to_plugin;
  boost::optional<std::string> to_alias;
  boost::optional<std::string> to_context;
  boost::optional<std::string> to_key;
  conflict_policy on_conflict = conflict_policy::refuse;
};

struct storage_admin_result {
  enum class code_type {
    ok,
    // There is no store at all (no database, no file): nothing was read and
    // nothing was created. The message names the file looked for.
    nothing_stored,
    // Another process holds the database for longer than the busy timeout.
    // Nothing was changed; try again.
    busy,
    // The operation was refused (a conflict, a selection that names several
    // owners, ...). Nothing was changed.
    refused,
    failed
  };
  code_type code = code_type::ok;
  // Why it was not ok; for an ok result, a warning worth showing (empty when
  // there is none).
  std::string message;

  bool ok() const { return code == code_type::ok; }
  static storage_admin_result success() { return storage_admin_result(); }
  static storage_admin_result make(code_type code, std::string message) {
    storage_admin_result r;
    r.code = code;
    r.message = std::move(message);
    return r;
  }
};

// What a change did (or, for a dry run, would do).
struct storage_change_report {
  // Entries deleted, moved, imported or pruned.
  std::size_t changed = 0;
  // Of those: entries already there that were replaced.
  std::size_t replaced = 0;
  // Entries left alone: import, an entry already there kept; rename
  // --merge, an entry dropped because the target kept its own.
  std::size_t kept = 0;
  // Entries that had expired: deleted along with the rest (delete), not
  // moved (rename) or not imported (import).
  std::size_t expired = 0;
  // Owners left with nothing that were removed.
  std::size_t owners_removed = 0;
  // owner/context/key of every conflict (an entry already there).
  std::vector<std::string> conflicts;
};

class storage_admin {
 public:
  virtual ~storage_admin() = default;

  // What this store is: "sqlite" or "file", and the file it keeps.
  virtual std::string kind() const = 0;
  virtual std::string location() const = 0;
  // Whether entries carry lifetime and times, and transient ones expire. The
  // file store records none of it.
  virtual bool records_metadata() const = 0;
  // Whether a change is written straight to disk and seen by a running
  // agent. The file store is held in memory by the agent and rewritten whole
  // at shutdown, so a change made beside a running agent is lost then.
  virtual bool writes_through() const = 0;
  // Whether owners are known by one name only (see storage_selection).
  virtual bool owners_by_name() const = 0;

  // The selected entries, ordered by owner, context and key. A read only:
  // nothing is recorded as read, so listing keeps no transient entry alive,
  // and nothing is created, imported or pruned.
  virtual storage_admin_result admin_list(const storage_selection &selection, bool include_expired, record_list &records) = 0;
  // Delete the selected entries, expired ones included, and every owner left
  // with none. report.changed counts the ones that had not expired.
  virtual storage_admin_result admin_delete(const storage_selection &selection, bool dry_run, storage_change_report &report) = 0;
  virtual storage_admin_result admin_move(const storage_move &request, bool dry_run, storage_change_report &report) = 0;
  // Store records as given: owner, value, flags, lifetime, TTL and times
  // (a time of 0 is taken as now, last_read 0 as never read). keep_target
  // leaves an entry already there alone, refuse refuses the whole import
  // when there is one. A transient record that has already expired is not
  // imported. Without a store there is nothing to import into (nothing_stored)
  // unless `create` says to start one.
  virtual storage_admin_result admin_import(const record_list &records, conflict_policy on_conflict, bool create, bool dry_run,
                                            storage_change_report &report) = 0;
  // Delete expired entries now.
  virtual storage_admin_result admin_prune(bool dry_run, storage_change_report &report) = 0;
};

// The time a transient entry expires at, or 0 for a persistent one.
std::int64_t storage_expires_at(const PB::Storage::Storage_Entry &entry);
// "plugin (alias a)", "plugin", "a (not adopted by a module yet)", ...: how
// the CLI names an owner.
std::string describe_owner(const std::string &plugin, const std::string &alias, bool by_name);

}  // namespace core
}  // namespace nsclient
