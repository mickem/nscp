// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <list>
#include <memory>
#include <nscapi/protobuf/storage.hpp>
#include <nsclient/logger/logger.hpp>
#include <string>

#include "path_manager.hpp"
#include "plugins/plugin_interface.hpp"
#include "storage_backend.hpp"

namespace nsclient {
namespace core {

typedef std::shared_ptr<plugin_interface> plugin_type;

// The core's key/value store: what modules keep through the storage API
// (CheckDisk trends, log and event log bookmarks, the WEB server's sessions,
// script state). Entries are keyed by (owner, context, key).
//
// Where they are kept is the backend's business (storage_backend.hpp), chosen
// when the core is built: SQLite (${storage-path}/nsclient.sqlite3, every put
// written through) in a build with NSCP_HAVE_SQLITE, the file store
// (${data-path}/nsclient.db, written whole by save()) in one without.
//
// Every public method is safe to call from any plugin's thread, and none lets
// an exception out: a failure is a false (or an empty list) and a line in the
// log, the way the store has always answered when its lock could not be had.
class storage_manager {
 public:
  // The owner the entries of a pre-version-2 file are held under until a
  // module claims them (see claim_legacy and storage_backend::legacy_owner).
  static const std::string legacy_owner;
  typedef storage_backend::entry_list entry_list;

 private:
  logging::logger_instance logger_;
  std::unique_ptr<storage_backend> backend_;

 public:
  // The backend this build keeps its state in.
  storage_manager(const path_instance &path, const logging::logger_instance &logger);
  // A given backend (the tests run one suite against each).
  storage_manager(const logging::logger_instance &logger, std::unique_ptr<storage_backend> backend);
  ~storage_manager();
  storage_manager(const storage_manager &) = delete;
  storage_manager &operator=(const storage_manager &) = delete;

  // Read (or open) the store, at boot. For SQLite this is also when a file
  // store an older agent left is imported.
  void load();
  // False when the entry was not taken (the store could not be had or the
  // write failed), so the caller can say so instead of reporting a write that
  // never happened.
  bool put(const storage_owner &owner, const ::PB::Storage::Storage_Entry &entry);
  // The entries of `context`, or false when the store could not be read: an
  // empty list alone would say "nothing stored", and a caller that then
  // writes its starting value loses what was there.
  // With a `key`, only that entry: and only that entry counts as read (see
  // storage_backend::try_get).
  bool try_get(const storage_owner &owner, const std::string &context, entry_list &entries, const std::string &key = std::string());
  // As try_get, for a caller to whom a failed read and an empty context are
  // the same thing.
  entry_list get(const storage_owner &owner, const std::string &context);
  // Move the legacy entries of `context` to `owner`, and return them - but
  // only when `owner` holds nothing in that context yet, so a module that
  // already has its own state never has it overwritten by the old shared
  // copy. Atomic, so two modules reading the same context at once cannot both
  // claim it. Returns an empty list when there was nothing to claim.
  entry_list claim_legacy(const storage_owner &owner, const std::string &context);
  // True when what has been put is on disk: written by this call, or, for
  // the file store, unchanged since nothing was ever put. False when it could
  // not be written; the reason is logged.
  bool save();
  // Release the store (at shutdown). A later call opens it again.
  void close();
  // Whether a rolled back transaction undoes its puts (see transaction).
  bool is_transactional() const;

  // The puts and gets of one storage request, as one unit (SQLite: one
  // database transaction; the file store: no-op). Ended by commit(), or
  // rolled back when it goes out of scope without one. While it is active
  // the thread that began it is the only one using the store, so begin,
  // use and end it on one thread.
  class transaction {
    storage_manager &store_;
    bool active_;

   public:
    explicit transaction(storage_manager &store);
    ~transaction();
    transaction(const transaction &) = delete;
    transaction &operator=(const transaction &) = delete;
    // False when none could be started; the operations then run one by one.
    bool active() const { return active_; }
    bool commit();
    void rollback();

   private:
    logging::logger_instance get_logger() const { return store_.get_logger(); }
  };

 private:
  logging::logger_instance get_logger() const { return logger_; }
};
typedef std::shared_ptr<storage_manager> storage_manager_instance;

}  // namespace core
}  // namespace nsclient
