// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#ifdef NSCP_HAVE_SQLITE

#include <boost/thread/recursive_mutex.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <nsclient/logger/logger.hpp>
#include <string>

#include "path_manager.hpp"
#include "storage_admin.hpp"
#include "storage_backend.hpp"

struct sqlite3;
struct sqlite3_stmt;

namespace nsclient {
namespace core {

// The store kept in SQLite, ${storage-path}/nsclient.sqlite3. Write-through:
// every put is a committed write and every get a query, nothing is held in
// memory, so a change another process makes to the database (a CLI) is seen
// at once and nothing has to be written at shutdown.
//
// One connection, opened on first use (or by load() at boot) and owned here;
// every use of it is serialised by mutex_, which is recursive so a
// transaction begun by storage_query_handler can hold it across the puts and
// gets of one request.
//
// The agent keeps running whatever the database does:
// - a file that is not a database, or not one of ours, is moved aside to
//   nsclient.sqlite3.corrupt-<timestamp> and a fresh one is started;
// - one written by a newer agent (schema_version above what this build
//   knows) is moved aside to nsclient.sqlite3.newer-<timestamp>, never
//   deleted, and a fresh one is started;
// - when no file can be had at all (permissions, a full disk, a move aside
//   that failed) the store is an in-memory database for the rest of the run,
//   and the log says that what is stored will not survive a restart;
// - a database locked by another process for longer than the busy timeout
//   is none of these: the operation fails, and the next one tries again.
//
// On the first open of a database that has not imported one yet, the file
// store an older agent left (${data-path}/nsclient.db) is read and copied in,
// in one transaction, and renamed nsclient.db.bak (see import_legacy_file).
// What it imports is persistent. On Windows ${data-path} is a folder in the
// profile of the running account, so only the service looks there (see
// pending_legacy_file).
//
// Nobody but the service's account and administrators may read the files:
// see storage_files.
//
// Entries are PERSISTENT unless a put says TRANSIENT; a transient entry
// expires once it has not been written or read for its TTL (see
// storage_backend for the contract, the constants below for the timing).
//
// It is also what `nscp storage` works on (storage_admin): a separate
// connection from another process, which is safe beside a running agent -
// every change is one BEGIN IMMEDIATE transaction, and a database the agent
// holds longer than the busy timeout is reported as busy, never as damaged.
// The administrative operations never move a database aside, never fall back
// to memory, and the read-only ones never create, import or prune anything.
class storage_sqlite_backend : public storage_backend, public storage_admin {
 public:
  // The layout this build creates and understands. A database with a higher
  // one was written by a newer agent and is refused (moved aside).
  static const int schema_version = 1;
  // A read records when the entry was last read (last_read). For a
  // persistent entry, where the time is only information, it does so only
  // once the recorded time is at least this old, so reading an entry over
  // and over does not turn every read into a write. A transient entry's
  // expiry is counted from it, so there every read is recorded (to the
  // second): a coarser time would let an entry expire while it is in use.
  static constexpr std::int64_t last_read_granularity_seconds = 60;
  // Expired entries are deleted when the database is opened, and after that
  // by the first operation once this long has passed since the last time.
  // There is no thread for it: an entry that has expired is never returned
  // whether or not it has been deleted yet, so this only bounds how long its
  // row takes up room.
  static constexpr std::int64_t prune_interval_seconds = 60 * 60;

  // Where the store's idea of "now" (unix seconds) comes from: the system
  // clock, unless a test replaces it. Takes effect at the next operation.
  typedef std::function<std::int64_t()> clock_type;
  void set_clock(clock_type clock);

  // Whether this process may take what is in ${data-path} for the service's
  // (storage_files::is_service_process, unless a test replaces it).
  typedef std::function<bool()> service_check;
  void set_service_check(service_check check);

  storage_sqlite_backend(path_instance path, logging::logger_instance logger, std::string file = "${storage-path}/nsclient.sqlite3",
                         std::string legacy_file = "${data-path}/nsclient.db");
  // A database somebody named (`nscp storage --database`): `file` is the file
  // itself, not an expression. It is not the agent's, so nothing is imported
  // into it, and its owner and permissions are left alone.
  static std::unique_ptr<storage_sqlite_backend> standalone(path_instance path, logging::logger_instance logger, std::string file);
  ~storage_sqlite_backend() override;
  storage_sqlite_backend(const storage_sqlite_backend &) = delete;
  storage_sqlite_backend &operator=(const storage_sqlite_backend &) = delete;

  void load() override;
  bool put(const storage_owner &owner, const PB::Storage::Storage_Entry &entry) override;
  bool try_get(const storage_owner &owner, const std::string &context, const std::string &key, entry_list &entries) override;
  entry_list claim_legacy(const storage_owner &owner, const std::string &context) override;
  bool save() override;
  void close() override;
  bool begin() override;
  bool commit() override;
  void rollback() override;
  bool is_transactional() const override { return true; }

  std::string get_filename() const;
  // True when no file could be had and the store lives in memory.
  bool is_in_memory();

  // storage_admin (`nscp storage`).
  std::string kind() const override { return "sqlite"; }
  std::string location() const override { return get_filename(); }
  bool records_metadata() const override { return true; }
  bool writes_through() const override { return true; }
  bool owners_by_name() const override { return false; }
  storage_admin_result admin_list(const storage_selection &selection, bool include_expired, record_list &records) override;
  storage_admin_result admin_delete(const storage_selection &selection, bool dry_run, storage_change_report &report) override;
  storage_admin_result admin_move(const storage_move &request, bool dry_run, storage_change_report &report) override;
  storage_admin_result admin_import(const record_list &records, conflict_policy on_conflict, bool create, bool dry_run,
                                    storage_change_report &report) override;
  storage_admin_result admin_prune(bool dry_run, storage_change_report &report) override;

 private:
  enum class open_result { ok, corrupt, newer, busy, failed };

  path_instance path_;
  logging::logger_instance logger_;
  std::string file_;
  std::string legacy_file_;
  // See standalone().
  bool standalone_;
  service_check service_check_;
  boost::recursive_timed_mutex mutex_;
  sqlite3 *db_;
  bool in_memory_;
  // No database could be had, not even in memory: every operation fails.
  bool broken_;
  bool in_transaction_;
  // A transaction that was asked for while there was no store to open
  // (nothing_stored()): BEGIN is put off until the first put, so a request
  // that only reads does not create the database.
  bool deferred_begin_;
  // Whether an owner known only by name (plugin '', see the schema comment in
  // the .cpp) may be waiting for its module. Worked out when the database is
  // opened and after an import, so an operation only looks for one to adopt
  // while there can be one.
  bool has_unresolved_;
  clock_type clock_;
  // When expired entries were last deleted (now() at the time), 0 for never.
  std::int64_t last_prune_;

  sqlite3_stmt *select_owner_;
  sqlite3_stmt *adopt_owner_;
  sqlite3_stmt *merge_entries_;
  sqlite3_stmt *delete_owner_;
  sqlite3_stmt *any_unresolved_;
  sqlite3_stmt *insert_owner_;
  sqlite3_stmt *upsert_entry_;
  sqlite3_stmt *select_entries_;
  sqlite3_stmt *has_entries_;
  sqlite3_stmt *move_entries_;
  sqlite3_stmt *select_meta_;
  sqlite3_stmt *upsert_meta_;
  sqlite3_stmt *touch_entries_;
  sqlite3_stmt *prune_entries_;
  sqlite3_stmt *drop_expired_;
  sqlite3_stmt *drop_owner_expired_;
  // Only `nscp storage` uses these: prepared the first time it does
  // (prepare_admin_statements), so an agent never prepares them.
  sqlite3_stmt *admin_select_;
  sqlite3_stmt *admin_delete_;
  sqlite3_stmt *admin_drop_empty_owners_;
  sqlite3_stmt *admin_entry_state_;
  sqlite3_stmt *admin_delete_entry_;
  sqlite3_stmt *admin_move_entry_;
  sqlite3_stmt *admin_put_;

  logging::logger_instance get_logger() const { return logger_; }

  // All of these expect mutex_ to be held.
  bool ensure_open();
  // True while there is nothing to read: no database is open, and neither
  // the database file nor an old file store waiting to be imported exists.
  // The file is created by the first put, not by starting the agent - an
  // agent that stores nothing leaves nothing in its data folder, as the file
  // store never did, and neither does a one-shot `nscp client` or `nscp test`.
  bool nothing_stored() const;
  // The old file store to import, or "" when there is none for this process:
  // on Windows, unless the operator set ${data-path}, only the service's is.
  // An administrator's own profile may well hold an nsclient.db, from a
  // command run under an older version; importing that would put its entries
  // in the service's store, and record the import as done.
  std::string pending_legacy_file() const;
  enum class access {
    // Only to read (`nscp storage list`): the tables of an existing database
    // are checked without taking the write lock, so a reader does not wait
    // for an agent in the middle of a request.
    read,
    // An existing database only: never a file, or tables, that were not there.
    existing,
    create
  };
  open_result open_database(const std::string &name, std::string &error, access how = access::create);
  open_result create_or_check_schema(std::string &error, access how);
  // Before SQLite opens `file`: its folder, and a file only the service's
  // account can read (storage_files).
  bool prepare_file(const std::string &file, std::string &error, access how);
  // What the tables must have for this build to read them (see kSchema).
  open_result check_tables(std::string &error);
  // An SQLite result code: SQLITE_OK, or why a statement was not prepared.
  int prepare_statements(std::string &error);
  // A database this process has just created is for the service: when a root
  // run made it (a CLI command, a package script), hand it to the owner of
  // the directory it is in. Before SQLite opens it: SQLite, as root, gives
  // the -wal and -shm files it creates the owner of the database.
  void hand_to_directory_owner(const std::string &file);
  void close_database();
  bool move_aside(const std::string &file, const std::string &tag, std::string &moved_to);
  void import_legacy_file(bool may_rename);
  bool exec(const char *sql);
  std::string last_error() const;

  bool find_owner(const storage_owner &owner, bool create, std::int64_t &id, bool &found);
  bool adopt_unresolved(const storage_owner &owner);
  bool refresh_unresolved();
  bool find_or_add_raw_owner(const std::string &plugin, const std::string &alias, std::int64_t &id);
  std::int64_t now() const;
  bool upsert(std::int64_t owner_id, const PB::Storage::Storage_Entry &entry, std::int64_t now);
  // The entries of a context that have not expired, with their metadata; and
  // last_read recorded for those whose recorded read is older than the
  // granularity.
  // With a `key`, only that entry is returned and only that one is read.
  bool select_entries(std::int64_t owner_id, const std::string &context, const std::string &key, entry_list &entries, std::int64_t now);
  // The owner's expired entries, in every context: gone as far as anyone can
  // tell, and only in the way of entries moved in under the same keys.
  bool drop_expired_of(std::int64_t owner_id, std::int64_t now);
  bool has_entries(std::int64_t owner_id, const std::string &context, bool &any, std::int64_t now);
  // Deletes the expired entries, in a transaction of its own; only outside
  // one, so a request that is rolled back cannot take the deletion with it.
  // `force`: whether or not prune_interval_seconds has passed.
  void prune_expired(bool force);
  bool read_meta(const std::string &key, std::string &value, bool &found);
  bool write_meta(const std::string &key, const std::string &value);

  // ----- storage_admin --------------------------------------------------
  // How an administrative operation may open the database.
  enum class admin_open_mode {
    // Only an existing database, as it is: nothing created, imported or
    // pruned. No database at all answers nothing_stored.
    read,
    // An existing database, or the one the agent would create to import an
    // old nsclient.db waiting next to it: write verbs work on what the agent
    // would see. Neither at all answers nothing_stored.
    write_existing,
    // Created when there is none (import --create).
    create
  };
  // An empty file counts as none: it is what a creation that was cut short
  // leaves, and there is nothing in it.
  //
  // Never moves a database aside and never falls back to memory: what this
  // build cannot use is reported and left for the agent to deal with.
  //
  // dry_run: a write verb that only says what it would do. When there is no
  // database yet it works on a copy in memory (with the old nsclient.db
  // imported into it, if one is waiting), so a dry run creates nothing.
  storage_admin_result admin_open(admin_open_mode mode, bool dry_run = false);
  int prepare_admin_statements(std::string &error);
  // Why the last statement failed: busy when another process holds the
  // database, failed otherwise.
  storage_admin_result admin_failure(const std::string &what) const;
  struct admin_row {
    std::int64_t owner_id;
    storage_record record;
  };
  bool admin_select_rows(const storage_selection &selection, bool include_expired, std::int64_t now, std::vector<admin_row> &rows);
  enum class entry_state { absent, live, expired };
  bool admin_entry_state(std::int64_t owner_id, const std::string &context, const std::string &key, std::int64_t now, entry_state &state);
  bool admin_delete_one(std::int64_t owner_id, const std::string &context, const std::string &key);
  bool admin_drop_empty_owners(std::size_t &removed);
  // The entries of an old nsclient.db the agent has not imported yet (it
  // will, the next time it opens the database), as they will be once it has:
  // under owners known by name only. For the read-only verbs, which must not
  // import it themselves.
  bool admin_pending_legacy(record_list &records, std::string &warning);

  friend class sqlite_operation;
};

}  // namespace core
}  // namespace nsclient

#endif
