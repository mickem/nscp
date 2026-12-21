// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#ifdef NSCP_HAVE_SQLITE

#include <boost/thread/recursive_mutex.hpp>
#include <cstdint>
#include <functional>
#include <nsclient/logger/logger.hpp>
#include <string>

#include "path_manager.hpp"
#include "storage_backend.hpp"

struct sqlite3;
struct sqlite3_stmt;

namespace nsclient {
namespace core {

// The store kept in SQLite, ${data-path}/nsclient.sqlite3. Write-through:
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
// What it imports is persistent.
//
// Entries are PERSISTENT unless a put says TRANSIENT; a transient entry
// expires once it has not been written or read for its TTL (see
// storage_backend for the contract, the constants below for the timing).
class storage_sqlite_backend : public storage_backend {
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

  storage_sqlite_backend(path_instance path, logging::logger_instance logger, std::string file = "${data-path}/nsclient.sqlite3",
                         std::string legacy_file = "${data-path}/nsclient.db");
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

 private:
  enum class open_result { ok, corrupt, newer, busy, failed };

  path_instance path_;
  logging::logger_instance logger_;
  std::string file_;
  std::string legacy_file_;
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

  logging::logger_instance get_logger() const { return logger_; }

  // All of these expect mutex_ to be held.
  bool ensure_open();
  // True while there is nothing to read: no database is open, and neither
  // the database file nor an old file store waiting to be imported exists.
  // The file is created by the first put, not by starting the agent - an
  // agent that stores nothing leaves nothing in its data folder, as the file
  // store never did, and neither does a one-shot `nscp client` or `nscp test`.
  bool nothing_stored() const;
  open_result open_database(const std::string &name, std::string &error);
  open_result create_or_check_schema(std::string &error);
  // What the tables must have for this build to read them (see kSchema).
  open_result check_tables(std::string &error);
  // An SQLite result code: SQLITE_OK, or why a statement was not prepared.
  int prepare_statements(std::string &error);
  // A database this process has just created is for the service: when a root
  // run made it (a CLI command, a package script), hand it to the owner of
  // the directory it is in.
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

  friend class sqlite_operation;
};

}  // namespace core
}  // namespace nsclient

#endif
