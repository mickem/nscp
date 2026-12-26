// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#ifdef NSCP_HAVE_SQLITE

#include "storage_sqlite_backend.hpp"

#include <sqlite3.h>

#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/filesystem.hpp>
#include <boost/thread/locks.hpp>
#include <algorithm>
#include <ctime>
#include <fstream>
#include <map>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <utility>
#include <vector>

#include <net/socket/socket_helpers.hpp>

#include "storage_file_backend.hpp"
#include "storage_files.hpp"

// The schema. Final from the first version, so the changes planned on top of
// it (entries that expire, last-read tracking, renaming an alias, a CLI) need
// no migration:
//
// meta     key/value facts about the database itself: schema_version, and
//          imported_from / imported_at once the old file store was imported.
// owners   who entries belong to, as the module name (plugin) and the alias
//          it was loaded with (alias, "" for none) - two columns rather than
//          the one string the file store keeps, so an alias can be renamed or
//          a module's instances listed without guessing which a string was.
//
//          The file store recorded only that one string (the alias, or the
//          module name when there was none), so an entry imported from it
//          cannot be split: it is stored under plugin '' and alias = that
//          string. plugin '' always means "not known which module; alias is
//          the name the older store used". The first time a module touches
//          the store under that name it adopts the row - fills in plugin and
//          its real alias, or, when the module already has a row, moves the
//          entries it does not have itself over to it (adopt_unresolved) - so
//          imported state goes on being found exactly as before, and every
//          row that is used ends up fully known.
//
//          The legacy owner of a pre-version-2 file (entries held until a
//          module claims them, see storage_backend::legacy_owner) is the
//          owner ('', '') under the same rule: not known, name "".
// entries  one row per (owner, context, key). value is a BLOB so a binary
//          value comes back byte for byte, NULs included; context and key are
//          TEXT bound with their length, so they do too. lifetime is 0 for
//          a persistent entry and 1 for a transient one, whose ttl_seconds
//          (NULL for a persistent one) says how long it may go unused: it
//          expires at max(last_written, last_read) + ttl_seconds (see
//          the note on SQL below). created is kept when an entry is written
//          over, last_written is the time of the last put, last_read that of
//          the last read - every read of a transient entry, and for a persistent
//          one at most every last_read_granularity_seconds
//          (NULL: never read).
//          Times are unix seconds.
namespace {
const char *const kSchema[] = {
    "CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)",
    "CREATE TABLE owners (id INTEGER PRIMARY KEY, plugin TEXT NOT NULL, alias TEXT NOT NULL, UNIQUE(plugin, alias))",
    "CREATE TABLE entries ("
    "owner_id INTEGER NOT NULL REFERENCES owners(id) ON DELETE CASCADE, "
    "context TEXT NOT NULL, "
    "key TEXT NOT NULL, "
    "value BLOB NOT NULL, "
    "binary_data INTEGER NOT NULL, "
    "private_data INTEGER NOT NULL, "
    "lifetime INTEGER NOT NULL DEFAULT 0, "
    "ttl_seconds INTEGER, "
    "created INTEGER NOT NULL, "
    "last_written INTEGER NOT NULL, "
    "last_read INTEGER, "
    "PRIMARY KEY (owner_id, context, key)) WITHOUT ROWID",
};

std::int64_t unix_now() { return static_cast<std::int64_t>(std::time(nullptr)); }

// The lifetime column: anything but TRANSIENT (an unknown value from a newer
// caller included) is kept for good.
const int kPersistent = 0;
const int kTransient = 1;

// Every statement is a string literal, complete where it stands, with every
// value bound as a parameter: no SQL in this file is put together at run
// time, from constants or from anything else, so there is nothing for a later
// change to slip a value into. The price is that the test for "this entry has
// expired at the time bound to ?N" is written out in each statement that
// needs it:
//
//   (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?N)
//
// transient, and unused for its TTL. Keep the copies identical but for the
// parameter, or one statement hands back an entry another considers gone.
// The numbers in them are these constants, which is checked here because the
// literals cannot refer to them:
static_assert(kTransient == 1, "the SQL literals say lifetime = 1");
static_assert(nsclient::core::storage_backend::default_ttl_seconds == 2592000, "the SQL literals say coalesce(ttl_seconds, 2592000)");
static_assert(nsclient::core::storage_sqlite_backend::last_read_granularity_seconds == 60, "the SQL literals say last_read + 60");

// Binds a string as TEXT with its length, so an embedded NUL or bytes that
// are not UTF-8 are kept. SQLITE_STATIC: every caller steps the statement
// while the string is alive, and resets it before it goes.
int bind_text(sqlite3_stmt *stmt, int index, const std::string &value) {
  return sqlite3_bind_text(stmt, index, value.data(), static_cast<int>(value.size()), SQLITE_STATIC);
}
// value.data() is never null, so an empty value is a zero-length BLOB rather
// than NULL (which the NOT NULL column would refuse).
int bind_blob(sqlite3_stmt *stmt, int index, const std::string &value) {
  return sqlite3_bind_blob(stmt, index, value.data(), static_cast<int>(value.size()), SQLITE_STATIC);
}
std::string column_text(sqlite3_stmt *stmt, int index) {
  const unsigned char *text = sqlite3_column_text(stmt, index);
  const int size = sqlite3_column_bytes(stmt, index);
  if (text == nullptr || size <= 0) return std::string();
  return std::string(reinterpret_cast<const char *>(text), static_cast<std::size_t>(size));
}
std::string column_blob(sqlite3_stmt *stmt, int index) {
  const void *blob = sqlite3_column_blob(stmt, index);
  const int size = sqlite3_column_bytes(stmt, index);
  if (blob == nullptr || size <= 0) return std::string();
  return std::string(static_cast<const char *>(blob), static_cast<std::size_t>(size));
}

// Resets a cached statement (and drops its bindings) on every way out of the
// scope that used it, so the next use starts clean and no read transaction is
// left open by a statement that was not stepped to the end.
struct statement_use {
  sqlite3_stmt *stmt;
  explicit statement_use(sqlite3_stmt *s) : stmt(s) {}
  ~statement_use() {
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
  }
  statement_use(const statement_use &) = delete;
  statement_use &operator=(const statement_use &) = delete;
};

// Only what says the file itself is not a usable database. A database that
// is moved aside is replaced by an empty one, so nothing that can also mean
// "not now" (busy, an I/O error, out of memory) or "not this statement" (the
// generic SQLITE_ERROR, a constraint) may count. Tables that are not ours are
// found by looking at them (check_tables), not by guessing from a code.
bool is_corrupt_code(int rc) {
  switch (rc & 0xff) {
    case SQLITE_NOTADB:
    case SQLITE_CORRUPT:
    case SQLITE_FORMAT:
      return true;
    default:
      return false;
  }
}
bool is_busy_code(int rc) { return (rc & 0xff) == SQLITE_BUSY || (rc & 0xff) == SQLITE_LOCKED; }

// SQLite takes file names as UTF-8. The core's paths are native narrow
// strings, which on Windows are in the ANSI code page (the encoding every
// std::ifstream of them assumes), so go through the wide form there.
std::string sqlite_file_name(const std::string &name) {
#ifdef WIN32
  if (name == ":memory:") return name;
  return utf8::cvt<std::string>(boost::filesystem::path(name).wstring());
#else
  return name;
#endif
}

// Whether this account can open the file at all, asked once SQLite, which only
// says "unable to open database file", could not. (Its own handle is closed by
// then, see storage_files.)
bool is_accessible(const std::string &name) {
  std::ifstream in(boost::filesystem::path(name).string().c_str(), std::ios::in | std::ios::binary);
  return in.is_open();
}

std::string timestamp() { return boost::posix_time::to_iso_string(boost::posix_time::second_clock::universal_time()); }
}  // namespace

namespace nsclient {
namespace core {

// Runs one public operation as a unit: a transaction of its own when none is
// open, or a savepoint inside the one storage_query_handler began, so an
// operation that fails half way leaves nothing behind either way.
class sqlite_operation {
  storage_sqlite_backend &backend_;
  bool savepoint_;
  bool active_;

 public:
  explicit sqlite_operation(storage_sqlite_backend &backend) : backend_(backend), savepoint_(false), active_(false) {}
  ~sqlite_operation() {
    if (active_) rollback();
  }
  sqlite_operation(const sqlite_operation &) = delete;
  sqlite_operation &operator=(const sqlite_operation &) = delete;

  bool begin() {
    savepoint_ = sqlite3_get_autocommit(backend_.db_) == 0;
    active_ = backend_.exec(savepoint_ ? "SAVEPOINT storage_op" : "BEGIN IMMEDIATE");
    return active_;
  }
  bool commit() {
    if (!active_) return false;
    if (backend_.exec(savepoint_ ? "RELEASE storage_op" : "COMMIT")) {
      active_ = false;
      return true;
    }
    rollback();
    return false;
  }
  void rollback() {
    active_ = false;
    if (savepoint_) {
      sqlite3_exec(backend_.db_, "ROLLBACK TO storage_op; RELEASE storage_op", nullptr, nullptr, nullptr);
    } else if (sqlite3_get_autocommit(backend_.db_) == 0) {
      sqlite3_exec(backend_.db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    // An adoption may have been undone with the rest.
    backend_.refresh_unresolved();
  }
};

storage_sqlite_backend::storage_sqlite_backend(path_instance path, logging::logger_instance logger, std::string file, std::string legacy_file)
    : path_(std::move(path)),
      logger_(std::move(logger)),
      file_(std::move(file)),
      legacy_file_(std::move(legacy_file)),
      standalone_(false),
      service_check_(&storage_files::is_service_process),
      db_(nullptr),
      in_memory_(false),
      broken_(false),
      in_transaction_(false),
      deferred_begin_(false),
      has_unresolved_(false),
      clock_(&unix_now),
      last_prune_(0),
      select_owner_(nullptr),
      adopt_owner_(nullptr),
      merge_entries_(nullptr),
      delete_owner_(nullptr),
      any_unresolved_(nullptr),
      insert_owner_(nullptr),
      upsert_entry_(nullptr),
      select_entries_(nullptr),
      has_entries_(nullptr),
      move_entries_(nullptr),
      select_meta_(nullptr),
      upsert_meta_(nullptr),
      touch_entries_(nullptr),
      prune_entries_(nullptr),
      drop_expired_(nullptr),
      drop_owner_expired_(nullptr),
      admin_select_(nullptr),
      admin_delete_(nullptr),
      admin_drop_empty_owners_(nullptr),
      admin_entry_state_(nullptr),
      admin_delete_entry_(nullptr),
      admin_move_entry_(nullptr),
      admin_put_(nullptr) {}

storage_sqlite_backend::~storage_sqlite_backend() {
  try {
    close();
  } catch (...) {
  }
}

std::unique_ptr<storage_sqlite_backend> storage_sqlite_backend::standalone(path_instance path, logging::logger_instance logger, std::string file) {
  std::unique_ptr<storage_sqlite_backend> backend(new storage_sqlite_backend(std::move(path), std::move(logger), std::move(file), std::string()));
  backend->standalone_ = true;
  return backend;
}

std::string storage_sqlite_backend::get_filename() const { return standalone_ ? file_ : path_->expand_path(file_); }

std::string storage_sqlite_backend::pending_legacy_file() const {
  if (legacy_file_.empty()) return std::string();
  if (!service_check_() && !path_->is_overridden("data-path")) return std::string();
  const std::string file = path_->expand_path(legacy_file_);
  return boost::filesystem::is_regular_file(file) ? file : std::string();
}

void storage_sqlite_backend::set_service_check(service_check check) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_);
  service_check_ = check ? std::move(check) : service_check(&storage_files::is_service_process);
}

void storage_sqlite_backend::set_clock(clock_type clock) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_);
  clock_ = clock ? std::move(clock) : clock_type(&unix_now);
}

std::int64_t storage_sqlite_backend::now() const { return clock_(); }

bool storage_sqlite_backend::is_in_memory() {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_);
  if (!nothing_stored()) ensure_open();
  return in_memory_;
}

bool storage_sqlite_backend::nothing_stored() const {
  if (db_ != nullptr) return false;
  try {
    return !boost::filesystem::exists(get_filename()) && pending_legacy_file().empty();
  } catch (const std::exception &) {
    // Cannot tell: open it, and let that say what is wrong.
    return false;
  }
}

std::string storage_sqlite_backend::last_error() const {
  if (db_ == nullptr) return "no database";
  return utf8::utf8_from_native(sqlite3_errmsg(db_));
}

bool storage_sqlite_backend::exec(const char *sql) {
  char *message = nullptr;
  const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &message);
  if (rc != SQLITE_OK) {
    const std::string error = message ? message : sqlite3_errstr(rc);
    sqlite3_free(message);
    LOG_ERROR_CORE(std::string("Storage: ") + sql + " failed: " + error);
    return false;
  }
  return true;
}

// ----- opening ---------------------------------------------------------------

void storage_sqlite_backend::load() {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex.");
    return;
  }
  // Opened here when there is something to open (and an old file store is
  // imported at start rather than at some module's first read); otherwise
  // the first put creates it.
  if (!nothing_stored()) ensure_open();
}

bool storage_sqlite_backend::ensure_open() {
  if (db_ != nullptr) return true;
  if (broken_) return false;

  std::string error;
  const std::string file = get_filename();
  open_result result = open_database(file, error);
  if (result == open_result::busy) {
    // Another process holds the database. Not a reason to give up on it:
    // this operation fails, the next one tries again.
    LOG_ERROR_CORE("Storage: " + file + " is locked by another process, try again later: " + error);
    return false;
  }
  if (result == open_result::corrupt || result == open_result::newer) {
    const std::string tag = result == open_result::newer ? "newer" : "corrupt";
    std::string moved_to;
    if (move_aside(file, tag, moved_to)) {
      if (result == open_result::newer) {
        LOG_ERROR_CORE("Storage: " + file + " was written by a newer NSClient++ (" + error + "). It was moved to " + moved_to +
                       ", untouched, and an empty store was started in its place.");
      } else {
        LOG_ERROR_CORE("Storage: " + file + " could not be used (" + error + "). It was moved to " + moved_to + " and an empty store was started in its place.");
      }
      result = open_database(file, error);
    } else {
      result = open_result::failed;
      error = "could not move the unusable database aside";
    }
  }
  if (result == open_result::ok) {
    in_memory_ = false;
    import_legacy_file(true);
    prune_expired(true);
    return true;
  }

  LOG_ERROR_CORE("Storage: could not open " + file + ": " + error + ". The store is kept in memory: what modules store will not survive a restart.");
  if (open_database(":memory:", error) == open_result::ok) {
    in_memory_ = true;
    // The old file is read so the modules find their state for this run, but
    // left where it is (and the database records nothing): the next start
    // that has a file imports it for good.
    import_legacy_file(false);
    return true;
  }
  LOG_ERROR_CORE("Storage: not even an in-memory store could be opened (" + error + "): nothing can be stored.");
  broken_ = true;
  return false;
}

bool storage_sqlite_backend::prepare_file(const std::string &file, std::string &error, const access how) {
  const storage_files::reporter warn = [this](const std::string &line) { LOG_WARN_CORE("Storage: " + line); };
  const std::string folder = boost::filesystem::path(file).parent_path().string();
  boost::system::error_code ec;
  if (!standalone_ && how != access::read && boost::filesystem::is_directory(folder, ec)) storage_files::warn_unusable(folder, warn);
  if (how == access::create) {
    // The default folder is the store's own, and restricted to those who may
    // read it as it is made. One an operator named is the operator's.
    const bool own_folder = !standalone_ && !path_->is_overridden("storage-path");
    const std::string service_reference = standalone_ ? std::string() : path_->expand_path("${data-path}");
    if (!storage_files::create_folder(folder, own_folder, service_reference, error, warn)) return false;
    bool created = false;
    if (!storage_files::create_private(file, created, error)) return false;
    if (created && !standalone_) {
      hand_to_directory_owner(file);
      storage_files::share_with_folder_group(file, warn);
    }
  }
  if (!standalone_) {
    for (const char *suffix : {"", "-wal", "-shm"}) storage_files::make_private(file + suffix, warn);
#ifndef WIN32
    // Made (or left) by somebody the service is not. On Windows the folder
    // says who may use the database, and has been seen to.
    if (how != access::read) {
      const std::string warning = socket_helpers::service_access_warning({folder, file}, path_->expand_path("${data-path}"), true);
      if (!warning.empty()) warn(warning);
    }
#endif
  }
  return true;
}

storage_sqlite_backend::open_result storage_sqlite_backend::open_database(const std::string &name, std::string &error, const access how) {
  close_database();
  const bool memory = name == ":memory:";
  if (!memory) {
    try {
      if (!prepare_file(name, error, how)) return open_result::failed;
    } catch (const std::exception &e) {
      error = utf8::utf8_from_native(e.what());
      return open_result::failed;
    }
  }
  const int create_flag = how == access::create ? SQLITE_OPEN_CREATE : 0;
  sqlite3 *db = nullptr;
  int rc = sqlite3_open_v2(sqlite_file_name(name).c_str(), &db, SQLITE_OPEN_READWRITE | create_flag | SQLITE_OPEN_FULLMUTEX, nullptr);
  if (rc != SQLITE_OK) {
    error = db ? sqlite3_errmsg(db) : sqlite3_errstr(rc);
    sqlite3_close(db);
    return is_busy_code(rc) ? open_result::busy : open_result::failed;
  }
  db_ = db;
  sqlite3_busy_timeout(db_, 5000);

  // journal_mode answers with the mode it ended up in; anything but WAL (a
  // file system without shared memory, or :memory:) still works, with
  // readers and the writer blocking each other. The mode is a property of the
  // file, so opening one only to read it leaves it as it is.
  std::string mode;
  char *message = nullptr;
  if (how != access::read) {
    rc = sqlite3_exec(
        db_, "PRAGMA journal_mode=WAL",
        [](void *out, int columns, char **values, char **) {
          if (columns > 0 && values[0] != nullptr) *static_cast<std::string *>(out) = values[0];
          return 0;
        },
        &mode, &message);
  }
  if (rc == SQLITE_OK) {
    sqlite3_free(message);
    message = nullptr;
    rc = sqlite3_exec(db_, "PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON", nullptr, nullptr, &message);
  }
  if (rc != SQLITE_OK) {
    error = message ? message : sqlite3_errstr(rc);
    sqlite3_free(message);
    close_database();
    if (is_busy_code(rc)) return open_result::busy;
    return is_corrupt_code(rc) ? open_result::corrupt : open_result::failed;
  }
  if (!memory && how != access::read && mode != "wal") {
    LOG_WARN_CORE("Storage: " + name + " could not use WAL journaling (got " + mode + "), readers and writers will block each other");
  }

  const open_result schema = create_or_check_schema(error, how);
  if (schema != open_result::ok) {
    close_database();
    return schema;
  }
  // The tables were checked above, so a failure from here on says something
  // about this attempt (another process holding the database, an I/O error,
  // no memory), not about the file - unless SQLite says the file is damaged.
  // Only that moves it aside.
  auto classify = [&](const int code) {
    close_database();
    if (is_busy_code(code)) return open_result::busy;
    return is_corrupt_code(code) ? open_result::corrupt : open_result::failed;
  };
  rc = prepare_statements(error);
  if (rc != SQLITE_OK) return classify(rc);
  if (!refresh_unresolved()) {
    rc = sqlite3_errcode(db_);
    error = last_error();
    return classify(rc);
  }
  return open_result::ok;
}

void storage_sqlite_backend::hand_to_directory_owner(const std::string &file) {
  // A root run that is first to open the store (a package script, `sudo nscp
  // ...`) would otherwise leave a root-owned database the unprivileged
  // service cannot write - and, having imported and renamed nsclient.db,
  // nothing else for it to read. No-op unless root, and on Windows.
  try {
    const std::string reference = boost::filesystem::path(file).parent_path().string();
    std::string error;
    if (socket_helpers::adopt_file_owner(file, reference, error) == socket_helpers::owner_handoff::failed) {
      LOG_ERROR_CORE("Storage: " + error + ". The service may not be able to write its store; fix it with: " +
                     socket_helpers::chown_repair_hint(file, reference, false));
    }
  } catch (const std::exception &e) {
    LOG_ERROR_CORE("Storage: could not hand " + file + " to the service account: " + utf8::utf8_from_native(e.what()));
  }
}

storage_sqlite_backend::open_result storage_sqlite_backend::check_tables(std::string &error) {
  struct table {
    const char *name;
    const char *sql;
    long long columns;
  };
  const table tables[] = {
      {"meta", "SELECT count(*) FROM pragma_table_info('meta') WHERE name IN ('key', 'value')", 2},
      {"owners", "SELECT count(*) FROM pragma_table_info('owners') WHERE name IN ('id', 'plugin', 'alias')", 3},
      {"entries",
       "SELECT count(*) FROM pragma_table_info('entries') WHERE name IN ('owner_id', 'context', 'key', 'value', 'binary_data', 'private_data', "
       "'lifetime', 'ttl_seconds', 'created', 'last_written', 'last_read')",
       11},
  };
  for (const table &t : tables) {
    sqlite3_stmt *stmt = nullptr;
    long long found = -1;
    int rc = sqlite3_prepare_v2(db_, t.sql, -1, &stmt, nullptr);
    if (rc == SQLITE_OK) {
      rc = sqlite3_step(stmt);
      if (rc == SQLITE_ROW) {
        found = sqlite3_column_int64(stmt, 0);
        rc = SQLITE_OK;
      }
    }
    if (rc != SQLITE_OK) error = last_error();
    sqlite3_finalize(stmt);
    if (rc != SQLITE_OK) {
      if (is_busy_code(rc)) return open_result::busy;
      return is_corrupt_code(rc) ? open_result::corrupt : open_result::failed;
    }
    if (found != t.columns) {
      error = std::string("its ") + t.name + " table is not the one NSClient++ creates";
      return open_result::corrupt;
    }
  }
  return open_result::ok;
}

storage_sqlite_backend::open_result storage_sqlite_backend::create_or_check_schema(std::string &error, const access how) {
  // One transaction, so two agents (or an agent and a CLI) opening a new file
  // at once cannot both create the tables. A reader only looks, so it does
  // not need the write lock.
  char *message = nullptr;
  int rc = sqlite3_exec(db_, how == access::read ? "BEGIN" : "BEGIN IMMEDIATE", nullptr, nullptr, &message);
  auto fail = [&](int code) {
    error = message ? message : (db_ ? sqlite3_errmsg(db_) : sqlite3_errstr(code));
    sqlite3_free(message);
    message = nullptr;
    if (db_ && sqlite3_get_autocommit(db_) == 0) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    if (is_busy_code(code)) return open_result::busy;
    return is_corrupt_code(code) ? open_result::corrupt : open_result::failed;
  };
  if (rc != SQLITE_OK) return fail(rc);

  auto count = [&](const char *sql, long long &value) {
    sqlite3_stmt *stmt = nullptr;
    int r = sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr);
    if (r == SQLITE_OK) {
      r = sqlite3_step(stmt);
      if (r == SQLITE_ROW) {
        value = sqlite3_column_int64(stmt, 0);
        r = SQLITE_OK;
      }
    }
    sqlite3_finalize(stmt);
    return r;
  };

  long long has_meta = 0;
  rc = count("SELECT count(*) FROM sqlite_master WHERE type='table' AND name='meta'", has_meta);
  if (rc != SQLITE_OK) return fail(rc);
  if (has_meta == 0) {
    long long tables = 0;
    rc = count("SELECT count(*) FROM sqlite_master", tables);
    if (rc != SQLITE_OK) return fail(rc);
    if (tables != 0) {
      // A database, but not one of ours: never write our tables into it.
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
      error = "it is an SQLite database, but not an NSClient++ store";
      return open_result::corrupt;
    }
    if (how != access::create) {
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
      error = "it has no tables yet: another process is creating it, or was stopped while it did";
      return open_result::failed;
    }
    for (const char *sql : kSchema) {
      rc = sqlite3_exec(db_, sql, nullptr, nullptr, &message);
      if (rc != SQLITE_OK) return fail(rc);
    }
    sqlite3_stmt *seed = nullptr;
    rc = sqlite3_prepare_v2(db_, "INSERT INTO meta(key, value) VALUES ('schema_version', ?1), ('created', ?2)", -1, &seed, nullptr);
    if (rc == SQLITE_OK) {
      const std::string version = str::xtos(schema_version);
      const std::string created = str::xtos(now());
      bind_text(seed, 1, version);
      bind_text(seed, 2, created);
      rc = sqlite3_step(seed);
      if (rc == SQLITE_DONE) rc = SQLITE_OK;
    }
    sqlite3_finalize(seed);
    if (rc != SQLITE_OK) return fail(rc);
  } else {
    sqlite3_stmt *stmt = nullptr;
    rc = sqlite3_prepare_v2(db_, "SELECT value FROM meta WHERE key='schema_version'", -1, &stmt, nullptr);
    std::string version;
    if (rc == SQLITE_OK) {
      rc = sqlite3_step(stmt);
      if (rc == SQLITE_ROW) {
        version = column_text(stmt, 0);
        rc = SQLITE_OK;
      } else if (rc == SQLITE_DONE) {
        rc = SQLITE_OK;
      }
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_OK) return fail(rc);
    long long found = 0;
    try {
      found = version.empty() ? 0 : std::stoll(version);
    } catch (const std::exception &) {
      found = 0;
    }
    if (found > schema_version) {
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
      error = "schema version " + version + ", this build reads up to " + str::xtos(schema_version);
      return open_result::newer;
    }
    if (found < 1) {
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
      error = "no valid schema_version (" + version + ")";
      return open_result::corrupt;
    }
    const open_result tables = check_tables(error);
    if (tables != open_result::ok) {
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
      return tables;
    }
  }
  rc = sqlite3_exec(db_, "COMMIT", nullptr, nullptr, &message);
  if (rc != SQLITE_OK) return fail(rc);
  return open_result::ok;
}

int storage_sqlite_backend::prepare_statements(std::string &error) {
  struct statement {
    sqlite3_stmt **target;
    // A literal, never a std::string: see the note on SQL at the top.
    const char *sql;
  };
  const statement statements[] = {
      {&select_owner_, "SELECT id FROM owners WHERE plugin = ?1 AND alias = ?2"},
      // See the schema comment: an owner recorded only by name (plugin '') is
      // taken over by the module now using that name.
      {&adopt_owner_, "UPDATE owners SET plugin = ?1, alias = ?2 WHERE id = ?3"},
      // ...or, when the module has a row already, its entries are moved
      // there, except those the module has written itself since.
      {&merge_entries_,
       "INSERT OR IGNORE INTO entries(owner_id, context, key, value, binary_data, private_data, lifetime, ttl_seconds, created, last_written, last_read) "
       "SELECT ?1, context, key, value, binary_data, private_data, lifetime, ttl_seconds, created, last_written, last_read FROM entries WHERE owner_id = ?2"},
      {&delete_owner_, "DELETE FROM owners WHERE id = ?1"},
      {&any_unresolved_, "SELECT EXISTS (SELECT 1 FROM owners WHERE plugin = '' AND alias <> '')"},
      {&insert_owner_, "INSERT INTO owners(plugin, alias) VALUES (?1, ?2)"},
      // A put replaces the value and the lifetime. An entry that had expired
      // (but was not deleted yet) is a new one: it is created now, and was
      // never read. In the DO UPDATE the bare columns are the stored row's.
      {&upsert_entry_,
       "INSERT INTO entries(owner_id, context, key, value, binary_data, private_data, lifetime, ttl_seconds, created, last_written) "
       "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?8, ?9, ?7, ?7) "
       "ON CONFLICT(owner_id, context, key) DO UPDATE SET value = excluded.value, binary_data = excluded.binary_data, "
       "private_data = excluded.private_data, lifetime = excluded.lifetime, ttl_seconds = excluded.ttl_seconds, "
       "created = CASE WHEN (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?7) "
       "THEN excluded.created ELSE created END, "
       "last_read = CASE WHEN (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?7) "
       "THEN NULL ELSE last_read END, "
       "last_written = excluded.last_written"},
      {&select_entries_,
       "SELECT key, value, binary_data, private_data, lifetime, ttl_seconds, created, last_written, last_read FROM entries "
       "WHERE owner_id = ?1 AND context = ?2 AND (?4 = '' OR key = ?4) "
       "AND NOT (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?3) "
       "ORDER BY key"},
      // Every read of a transient entry is recorded (its expiry counts from
      // it); of a persistent one, once the recorded time is 60 s old.
      {&touch_entries_,
       "UPDATE entries SET last_read = ?3 WHERE owner_id = ?1 AND context = ?2 AND (?4 = '' OR key = ?4) "
       "AND (last_read IS NULL OR last_read + 60 <= ?3 OR (lifetime = 1 AND last_read < ?3)) "
       "AND NOT (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?3)"},
      {&has_entries_,
       "SELECT 1 FROM entries WHERE owner_id = ?1 AND context = ?2 "
       "AND NOT (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?3) "
       "LIMIT 1"},
      {&prune_entries_,
       "DELETE FROM entries WHERE (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?1)"},
      {&drop_expired_,
       "DELETE FROM entries WHERE owner_id = ?1 AND context = ?2 "
       "AND (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?3)"},
      {&drop_owner_expired_,
       "DELETE FROM entries WHERE owner_id = ?1 "
       "AND (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?2)"},
      {&move_entries_, "UPDATE entries SET owner_id = ?1 WHERE owner_id = ?2 AND context = ?3"},
      {&select_meta_, "SELECT value FROM meta WHERE key = ?1"},
      {&upsert_meta_, "INSERT INTO meta(key, value) VALUES (?1, ?2) ON CONFLICT(key) DO UPDATE SET value = excluded.value"},
  };
  for (const statement &s : statements) {
    const int rc = sqlite3_prepare_v2(db_, s.sql, -1, s.target, nullptr);
    if (rc != SQLITE_OK) {
      error = last_error();
      return rc;
    }
  }
  return SQLITE_OK;
}

void storage_sqlite_backend::close_database() {
  sqlite3_stmt **statements[] = {&select_owner_,  &adopt_owner_,   &merge_entries_,  &delete_owner_, &any_unresolved_, &insert_owner_,
                                 &upsert_entry_,  &select_entries_, &has_entries_,    &move_entries_, &select_meta_,    &upsert_meta_,
                                 &touch_entries_, &prune_entries_,  &drop_expired_,   &drop_owner_expired_,
                                 // `nscp storage`
                                 &admin_select_, &admin_delete_, &admin_drop_empty_owners_, &admin_entry_state_, &admin_delete_entry_,
                                 &admin_move_entry_, &admin_put_};
  for (sqlite3_stmt **s : statements) {
    sqlite3_finalize(*s);
    *s = nullptr;
  }
  if (db_ != nullptr) {
    if (sqlite3_get_autocommit(db_) == 0) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    // The last connection to close checkpoints the WAL into the file and
    // removes the -wal and -shm files.
    sqlite3_close_v2(db_);
    db_ = nullptr;
  }
}

bool storage_sqlite_backend::move_aside(const std::string &file, const std::string &tag, std::string &moved_to) {
  // Moved, never deleted: the file may be the only copy of what a newer agent
  // stored, or something a person wants to look at.
  try {
    std::string target = file + "." + tag + "-" + timestamp();
    for (int i = 1; boost::filesystem::exists(target); i++) {
      target = file + "." + tag + "-" + timestamp() + "-" + str::xtos(i);
    }
    // The journal files belong to the database: they go with it, under the
    // names SQLite looks for next to the moved file.
    for (const char *suffix : {"", "-wal", "-shm", "-journal"}) {
      const boost::filesystem::path from(file + suffix);
      if (boost::filesystem::exists(from)) {
        boost::filesystem::rename(from, boost::filesystem::path(target + suffix));
      }
    }
    moved_to = target;
    return true;
  } catch (const std::exception &e) {
    LOG_ERROR_CORE("Storage: could not move " + file + " aside: " + utf8::utf8_from_native(e.what()));
  }
  return false;
}

void storage_sqlite_backend::import_legacy_file(const bool may_rename) {
  std::string legacy;
  try {
    legacy = pending_legacy_file();
    if (legacy.empty()) return;
  } catch (const std::exception &e) {
    LOG_ERROR_CORE("Storage: could not look for an older agent's nsclient.db: " + utf8::utf8_from_native(e.what()));
    return;
  }
  std::string imported_from;
  bool found = false;
  if (!read_meta("imported_from", imported_from, found)) return;
  if (found) {
    // Imported once already. A file that has appeared since (an older agent
    // run in between) is not read again: it would put state back that has
    // since moved on.
    return;
  }

  // The reader the file store itself uses, so the format is parsed in one
  // place: entries of a pre-version-2 file come out under the legacy owner.
  storage_file_backend reader(path_, logger_, legacy_file_, legacy_file_ + ".tmp");
  const storage_file_backend::read_status read = reader.read();
  if (read == storage_file_backend::read_status::missing) return;
  if (read != storage_file_backend::read_status::complete) {
    // Not recorded as imported and not renamed: a file this account may not
    // read, or a read that failed half way, is as good as new once that is
    // put right, and recording it now would leave its entries behind for
    // good.
    LOG_ERROR_CORE("Storage: " + legacy + " could not be read to the end, so nothing was imported from it. It is left in place and tried again at the next start.");
    return;
  }

  sqlite_operation op(*this);
  if (!op.begin()) {
    LOG_ERROR_CORE("Storage: could not import " + legacy + ", it is tried again at the next start");
    return;
  }
  const std::int64_t now = this->now();
  std::map<std::string, std::int64_t> owners;
  bool ok = true;
  std::size_t count = 0;
  reader.for_each([&](const std::string &name, const PB::Storage::Storage_Entry &entry) {
    if (!ok) return;
    std::map<std::string, std::int64_t>::const_iterator cached = owners.find(name);
    std::int64_t owner_id = 0;
    if (cached != owners.end()) {
      owner_id = cached->second;
    } else if (find_or_add_raw_owner("", name, owner_id)) {
      owners[name] = owner_id;
    } else {
      ok = false;
      return;
    }
    if (!upsert(owner_id, entry, now)) {
      ok = false;
      return;
    }
    count++;
  });
  ok = ok && write_meta("imported_from", legacy) && write_meta("imported_at", str::xtos(now));
  if (!ok || !op.commit()) {
    LOG_ERROR_CORE("Storage: could not import " + legacy + " (" + last_error() + "), it is tried again at the next start");
    return;
  }
  // What was imported is held by name until its modules adopt it.
  refresh_unresolved();
  LOG_INFO_CORE("Storage: imported " + str::xtos(count) + " entries from " + legacy + (in_memory_ ? " into the in-memory store" : " into " + get_filename()));
  if (!may_rename) return;
  try {
    boost::filesystem::rename(legacy, legacy + ".bak");
    // It holds what the database does.
    storage_files::make_private(legacy + ".bak", [this](const std::string &line) { LOG_WARN_CORE("Storage: " + line); });
  } catch (const std::exception &e) {
    // Recorded as imported all the same (imported_from), so it is not read
    // again; it is only left under its old name.
    LOG_ERROR_CORE("Storage: imported " + legacy + " but could not rename it to " + legacy + ".bak: " + utf8::utf8_from_native(e.what()));
  }
}

// ----- statements ------------------------------------------------------------

bool storage_sqlite_backend::refresh_unresolved() {
  statement_use use(any_unresolved_);
  if (sqlite3_step(any_unresolved_) != SQLITE_ROW) return false;
  has_unresolved_ = sqlite3_column_int(any_unresolved_, 0) != 0;
  return true;
}

bool storage_sqlite_backend::adopt_unresolved(const storage_owner &owner) {
  // Only a real module adopts: the legacy owner ('', '') is claimed context
  // by context instead (claim_legacy).
  if (!has_unresolved_ || owner.module.empty()) return true;
  std::int64_t unresolved = 0;
  bool found = false;
  {
    statement_use use(select_owner_);
    const std::string empty;
    const std::string name = owner.name();
    bind_text(select_owner_, 1, empty);
    bind_text(select_owner_, 2, name);
    const int rc = sqlite3_step(select_owner_);
    if (rc == SQLITE_ROW) {
      unresolved = sqlite3_column_int64(select_owner_, 0);
      found = true;
    } else if (rc != SQLITE_DONE) {
      return false;
    }
  }
  if (!found) return true;
  std::int64_t own = 0;
  bool exists = false;
  {
    statement_use use(select_owner_);
    bind_text(select_owner_, 1, owner.module);
    bind_text(select_owner_, 2, owner.alias);
    const int rc = sqlite3_step(select_owner_);
    if (rc == SQLITE_ROW) {
      own = sqlite3_column_int64(select_owner_, 0);
      exists = true;
    } else if (rc != SQLITE_DONE) {
      return false;
    }
  }
  if (!exists) {
    statement_use use(adopt_owner_);
    bind_text(adopt_owner_, 1, owner.module);
    bind_text(adopt_owner_, 2, owner.alias);
    sqlite3_bind_int64(adopt_owner_, 3, unresolved);
    if (sqlite3_step(adopt_owner_) != SQLITE_DONE) return false;
  } else {
    // An entry of the module's own that has expired (and is only waiting to
    // be deleted) must not stand in for the one being moved in under its key.
    if (!drop_expired_of(own, now())) return false;
    {
      statement_use use(merge_entries_);
      sqlite3_bind_int64(merge_entries_, 1, own);
      sqlite3_bind_int64(merge_entries_, 2, unresolved);
      if (sqlite3_step(merge_entries_) != SQLITE_DONE) return false;
    }
    statement_use use(delete_owner_);
    sqlite3_bind_int64(delete_owner_, 1, unresolved);
    if (sqlite3_step(delete_owner_) != SQLITE_DONE) return false;
  }
  LOG_DEBUG_CORE("Storage: entries stored under " + owner.name() + " by an older agent now belong to " + owner.module +
                 (owner.alias.empty() ? std::string() : " (alias " + owner.alias + ")"));
  return refresh_unresolved();
}

bool storage_sqlite_backend::find_owner(const storage_owner &owner, const bool create, std::int64_t &id, bool &found) {
  found = false;
  if (!adopt_unresolved(owner)) return false;
  {
    statement_use use(select_owner_);
    bind_text(select_owner_, 1, owner.module);
    bind_text(select_owner_, 2, owner.alias);
    const int rc = sqlite3_step(select_owner_);
    if (rc == SQLITE_ROW) {
      id = sqlite3_column_int64(select_owner_, 0);
      found = true;
      return true;
    }
    if (rc != SQLITE_DONE) return false;
  }
  if (!create) return true;
  statement_use use(insert_owner_);
  bind_text(insert_owner_, 1, owner.module);
  bind_text(insert_owner_, 2, owner.alias);
  if (sqlite3_step(insert_owner_) != SQLITE_DONE) return false;
  id = sqlite3_last_insert_rowid(db_);
  found = true;
  return true;
}

bool storage_sqlite_backend::find_or_add_raw_owner(const std::string &plugin, const std::string &alias, std::int64_t &id) {
  {
    statement_use use(select_owner_);
    bind_text(select_owner_, 1, plugin);
    bind_text(select_owner_, 2, alias);
    const int rc = sqlite3_step(select_owner_);
    if (rc == SQLITE_ROW) {
      id = sqlite3_column_int64(select_owner_, 0);
      return true;
    }
    if (rc != SQLITE_DONE) return false;
  }
  statement_use use(insert_owner_);
  bind_text(insert_owner_, 1, plugin);
  bind_text(insert_owner_, 2, alias);
  if (sqlite3_step(insert_owner_) != SQLITE_DONE) return false;
  id = sqlite3_last_insert_rowid(db_);
  return true;
}

bool storage_sqlite_backend::upsert(const std::int64_t owner_id, const PB::Storage::Storage_Entry &entry, const std::int64_t now) {
  statement_use use(upsert_entry_);
  sqlite3_bind_int64(upsert_entry_, 1, owner_id);
  bind_text(upsert_entry_, 2, entry.context());
  bind_text(upsert_entry_, 3, entry.key());
  bind_blob(upsert_entry_, 4, entry.value());
  sqlite3_bind_int(upsert_entry_, 5, entry.binary_data() ? 1 : 0);
  sqlite3_bind_int(upsert_entry_, 6, entry.private_data() ? 1 : 0);
  sqlite3_bind_int64(upsert_entry_, 7, now);
  if (entry.lifetime() == PB::Storage::Storage_Entry::TRANSIENT) {
    sqlite3_bind_int(upsert_entry_, 8, kTransient);
    sqlite3_bind_int64(upsert_entry_, 9, entry.ttl_seconds() > 0 ? entry.ttl_seconds() : default_ttl_seconds);
  } else {
    sqlite3_bind_int(upsert_entry_, 8, kPersistent);
    sqlite3_bind_null(upsert_entry_, 9);
  }
  return sqlite3_step(upsert_entry_) == SQLITE_DONE;
}

bool storage_sqlite_backend::drop_expired_of(const std::int64_t owner_id, const std::int64_t now) {
  statement_use use(drop_owner_expired_);
  sqlite3_bind_int64(drop_owner_expired_, 1, owner_id);
  sqlite3_bind_int64(drop_owner_expired_, 2, now);
  return sqlite3_step(drop_owner_expired_) == SQLITE_DONE;
}

bool storage_sqlite_backend::select_entries(const std::int64_t owner_id, const std::string &context, const std::string &key, entry_list &entries,
                                            const std::int64_t now) {
  entry_list found;
  bool stale = false;
  {
    statement_use use(select_entries_);
    sqlite3_bind_int64(select_entries_, 1, owner_id);
    bind_text(select_entries_, 2, context);
    sqlite3_bind_int64(select_entries_, 3, now);
    bind_text(select_entries_, 4, key);
    for (;;) {
      const int rc = sqlite3_step(select_entries_);
      if (rc == SQLITE_DONE) break;
      if (rc != SQLITE_ROW) return false;
      PB::Storage::Storage_Entry e;
      e.set_context(context);
      e.set_key(column_text(select_entries_, 0));
      e.set_value(column_blob(select_entries_, 1));
      e.set_binary_data(sqlite3_column_int(select_entries_, 2) != 0);
      e.set_private_data(sqlite3_column_int(select_entries_, 3) != 0);
      if (sqlite3_column_int(select_entries_, 4) == kTransient) {
        e.set_lifetime(PB::Storage::Storage_Entry::TRANSIENT);
        const std::int64_t ttl = sqlite3_column_type(select_entries_, 5) == SQLITE_NULL ? 0 : sqlite3_column_int64(select_entries_, 5);
        e.set_ttl_seconds(ttl > 0 ? ttl : default_ttl_seconds);
      }
      e.set_created(sqlite3_column_int64(select_entries_, 6));
      e.set_last_written(sqlite3_column_int64(select_entries_, 7));
      const bool read = sqlite3_column_type(select_entries_, 8) != SQLITE_NULL;
      e.set_last_read(read ? sqlite3_column_int64(select_entries_, 8) : 0);
      // The same test touch_entries_ makes: a transient entry's expiry is
      // counted from last_read, so every read of one is recorded.
      const bool transient = e.lifetime() == PB::Storage::Storage_Entry::TRANSIENT;
      if (!read || e.last_read() + last_read_granularity_seconds <= now || (transient && e.last_read() < now)) {
        e.set_last_read(now);
        stale = true;
      }
      found.push_back(e);
    }
  }
  if (stale) {
    // This read is a use: it is what keeps a transient entry from expiring.
    statement_use use(touch_entries_);
    sqlite3_bind_int64(touch_entries_, 1, owner_id);
    bind_text(touch_entries_, 2, context);
    sqlite3_bind_int64(touch_entries_, 3, now);
    bind_text(touch_entries_, 4, key);
    if (sqlite3_step(touch_entries_) != SQLITE_DONE) return false;
  }
  for (PB::Storage::Storage_Entry &e : found) {
    if (e.lifetime() == PB::Storage::Storage_Entry::TRANSIENT) {
      e.set_expires((std::max)(e.last_written(), e.last_read()) + e.ttl_seconds());
    }
  }
  entries.splice(entries.end(), found);
  return true;
}

bool storage_sqlite_backend::has_entries(const std::int64_t owner_id, const std::string &context, bool &any, const std::int64_t now) {
  statement_use use(has_entries_);
  sqlite3_bind_int64(has_entries_, 1, owner_id);
  bind_text(has_entries_, 2, context);
  sqlite3_bind_int64(has_entries_, 3, now);
  const int rc = sqlite3_step(has_entries_);
  if (rc != SQLITE_ROW && rc != SQLITE_DONE) return false;
  any = rc == SQLITE_ROW;
  return true;
}

bool storage_sqlite_backend::read_meta(const std::string &key, std::string &value, bool &found) {
  statement_use use(select_meta_);
  bind_text(select_meta_, 1, key);
  const int rc = sqlite3_step(select_meta_);
  if (rc == SQLITE_ROW) {
    value = column_text(select_meta_, 0);
    found = true;
    return true;
  }
  found = false;
  if (rc == SQLITE_DONE) return true;
  LOG_ERROR_CORE("Storage: could not read " + key + ": " + last_error());
  return false;
}

bool storage_sqlite_backend::write_meta(const std::string &key, const std::string &value) {
  statement_use use(upsert_meta_);
  bind_text(upsert_meta_, 1, key);
  bind_text(upsert_meta_, 2, value);
  return sqlite3_step(upsert_meta_) == SQLITE_DONE;
}

void storage_sqlite_backend::prune_expired(const bool force) {
  if (db_ == nullptr) return;
  // Inside a transaction (a request's) the deletion would be undone with it
  // if it were rolled back. The next operation outside one does it instead;
  // begin() is one, so every request is a chance.
  if (sqlite3_get_autocommit(db_) == 0) return;
  const std::int64_t t = now();
  if (!force && last_prune_ != 0 && t >= last_prune_ && t - last_prune_ < prune_interval_seconds) return;
  last_prune_ = t;
  sqlite_operation op(*this);
  if (!op.begin()) return;
  int deleted = 0;
  {
    statement_use use(prune_entries_);
    sqlite3_bind_int64(prune_entries_, 1, t);
    if (sqlite3_step(prune_entries_) != SQLITE_DONE) {
      LOG_ERROR_CORE("Storage: could not delete expired entries: " + last_error());
      return;
    }
    deleted = sqlite3_changes(db_);
  }
  if (!op.commit()) return;
  if (deleted > 0) LOG_DEBUG_CORE("Storage: deleted " + str::xtos(deleted) + " expired entries");
}

// ----- the store -------------------------------------------------------------

bool storage_sqlite_backend::put(const storage_owner &owner, const PB::Storage::Storage_Entry &entry) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex.");
    return false;
  }
  if (!ensure_open()) return false;
  prune_expired(false);
  if (deferred_begin_) {
    // The request's transaction, put off until there was something to write.
    if (!exec("BEGIN IMMEDIATE")) return false;
    deferred_begin_ = false;
  }
  sqlite_operation op(*this);
  std::int64_t owner_id = 0;
  bool found = false;
  if (!op.begin() || !find_owner(owner, true, owner_id, found) || !upsert(owner_id, entry, now()) || !op.commit()) {
    LOG_ERROR_CORE("Storage: " + entry.context() + "/" + entry.key() + " of " + owner.name() + " was not stored: " + last_error());
    return false;
  }
  return true;
}

bool storage_sqlite_backend::try_get(const storage_owner &owner, const std::string &context, const std::string &key, entry_list &entries) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex.");
    return false;
  }
  if (nothing_stored()) return true;
  if (!ensure_open()) return false;
  prune_expired(false);
  sqlite_operation op(*this);
  std::int64_t owner_id = 0;
  bool found = false;
  // Collected apart: a read that fails half way must not leave part of an
  // answer in `entries`.
  entry_list read;
  if (!op.begin() || !find_owner(owner, false, owner_id, found) || (found && !select_entries(owner_id, context, key, read, now())) || !op.commit()) {
    LOG_ERROR_CORE("Storage: " + context + " of " + owner.name() + " could not be read: " + last_error());
    return false;
  }
  entries.splice(entries.end(), read);
  return true;
}

storage_backend::entry_list storage_sqlite_backend::claim_legacy(const storage_owner &owner, const std::string &context) {
  entry_list ret;
  const std::string name = owner.name();
  if (name == legacy_owner) {
    return ret;
  }
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex.");
    return ret;
  }
  if (nothing_stored() || !ensure_open()) return ret;
  prune_expired(false);
  const std::int64_t t = now();
  // One unit: the check that the module has nothing of its own, and the move,
  // so two modules reading the same context at once cannot both claim it
  // (and another process cannot write in between).
  sqlite_operation op(*this);
  if (!op.begin()) return ret;
  std::int64_t legacy_id = 0;
  bool found = false;
  if (!find_owner(storage_owner(legacy_owner, legacy_owner), false, legacy_id, found)) {
    LOG_ERROR_CORE("Storage: could not look for pre-upgrade entries of " + context + ": " + last_error());
    return ret;
  }
  bool any = false;
  if (!found || !has_entries(legacy_id, context, any, t) || !any) {
    return ret;
  }
  std::int64_t owner_id = 0;
  bool own = false;
  if (!find_owner(owner, true, owner_id, found) || !has_entries(owner_id, context, own, t)) {
    LOG_ERROR_CORE("Storage: could not claim pre-upgrade entries of " + context + " for " + name + ": " + last_error());
    return ret;
  }
  if (own) {
    return ret;
  }
  {
    // What the module had here has expired, and is gone as far as anyone
    // can tell; its rows would only be in the way of the entries moved in
    // under the same keys.
    statement_use use(drop_expired_);
    sqlite3_bind_int64(drop_expired_, 1, owner_id);
    bind_text(drop_expired_, 2, context);
    sqlite3_bind_int64(drop_expired_, 3, t);
    if (sqlite3_step(drop_expired_) != SQLITE_DONE) {
      LOG_ERROR_CORE("Storage: could not claim pre-upgrade entries of " + context + " for " + name + ": " + last_error());
      return ret;
    }
  }
  bool moved = false;
  {
    statement_use use(move_entries_);
    sqlite3_bind_int64(move_entries_, 1, owner_id);
    sqlite3_bind_int64(move_entries_, 2, legacy_id);
    bind_text(move_entries_, 3, context);
    moved = sqlite3_step(move_entries_) == SQLITE_DONE;
  }
  if (!moved || !select_entries(owner_id, context, std::string(), ret, t) || !op.commit()) {
    LOG_ERROR_CORE("Storage: could not claim pre-upgrade entries of " + context + " for " + name + ": " + last_error());
    ret.clear();
    return ret;
  }
  if (!ret.empty()) {
    LOG_INFO_CORE("Storage: moved " + str::xtos(ret.size()) + " entries of " + context + " from the shared pre-upgrade store to " + name);
  }
  return ret;
}

bool storage_sqlite_backend::save() {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex, storage not saved.");
    return false;
  }
  if (db_ == nullptr) {
    // Never opened, so nothing was put: nothing to make durable. Never
    // opened because nothing could be is another matter.
    return !broken_;
  }
  if (in_memory_) {
    LOG_ERROR_CORE("Storage: the store is in memory (" + get_filename() + " could not be opened), nothing can be written to disk");
    return false;
  }
  // Every put is committed already. What a checkpoint adds is the fsync: the
  // WAL is copied into the database file and the file synced, so a committed
  // write survives a power loss too, not only a crash of the process.
  int log_frames = 0;
  int checkpointed = 0;
  const int rc = sqlite3_wal_checkpoint_v2(db_, nullptr, SQLITE_CHECKPOINT_FULL, &log_frames, &checkpointed);
  if (rc != SQLITE_OK) {
    LOG_ERROR_CORE("Storage: could not write " + get_filename() + " to disk: " + last_error());
    return false;
  }
  return true;
}

void storage_sqlite_backend::close() {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex, storage not closed.");
    return;
  }
  close_database();
  in_memory_ = false;
  broken_ = false;
}

bool storage_sqlite_backend::begin() {
  // Held from here until commit() or rollback(): the transaction is this
  // connection's, so no other thread may use it in between.
  if (!mutex_.timed_lock(boost::get_system_time() + boost::posix_time::seconds(5))) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get storage mutex.");
    return false;
  }
  if (in_transaction_) {
    // Only storage_query_handler begins one, and never inside another.
    LOG_ERROR_CORE("Storage: a transaction is already open");
    mutex_.unlock();
    return false;
  }
  if (nothing_stored()) {
    deferred_begin_ = true;
  } else if (!ensure_open()) {
    mutex_.unlock();
    return false;
  } else {
    // Before the transaction, so it is not taken back with a rollback.
    prune_expired(false);
    if (!exec("BEGIN IMMEDIATE")) {
      mutex_.unlock();
      return false;
    }
  }
  in_transaction_ = true;
  return true;
}

bool storage_sqlite_backend::commit() {
  bool ok = false;
  if (in_transaction_ && deferred_begin_) {
    // Nothing was written, so nothing was begun: nothing to commit.
    ok = true;
  } else if (in_transaction_ && db_ != nullptr) {
    ok = exec("COMMIT");
    if (!ok && sqlite3_get_autocommit(db_) == 0) {
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    if (!ok) refresh_unresolved();
  }
  in_transaction_ = false;
  deferred_begin_ = false;
  mutex_.unlock();
  return ok;
}

void storage_sqlite_backend::rollback() {
  if (in_transaction_ && db_ != nullptr && sqlite3_get_autocommit(db_) == 0) {
    sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    refresh_unresolved();
  }
  in_transaction_ = false;
  deferred_begin_ = false;
  mutex_.unlock();
}

// ----- storage_admin (`nscp storage`) ----------------------------------------

namespace {
typedef storage_admin_result::code_type admin_code;

// The selection is bound as four (flag, value) pairs: ?1/?2 plugin, ?3/?4
// alias, ?5/?6 context, ?7/?8 key. A flag of 0 means "any", so a part that is
// set to "" still matches "" only - which is how an owner known by name only
// (plugin '') is selected. The statements spell the test out as
// (?N = 0 OR column = ?N+1); see the note on SQL at the top.
void bind_selection(sqlite3_stmt *stmt, const storage_selection &selection) {
  static const std::string none;
  const boost::optional<std::string> *parts[] = {&selection.plugin, &selection.alias, &selection.context, &selection.key};
  int index = 1;
  for (const boost::optional<std::string> *part : parts) {
    sqlite3_bind_int(stmt, index, *part ? 1 : 0);
    bind_text(stmt, index + 1, *part ? part->value() : none);
    index += 2;
  }
}

std::string entry_name(const std::string &plugin, const std::string &alias, const std::string &context, const std::string &key) {
  return describe_owner(plugin, alias, false) + " / " + context + " / " + key;
}
}  // namespace

int storage_sqlite_backend::prepare_admin_statements(std::string &error) {
  if (admin_select_ != nullptr) return SQLITE_OK;
  struct statement {
    sqlite3_stmt **target;
    // A literal, never a std::string: see the note on SQL at the top.
    const char *sql;
  };
  const statement statements[] = {
      // The selected entries with their owners; expired ones only when ?10
      // is 1, and column 13 says which those are. Nothing here records a
      // read.
      {&admin_select_,
       "SELECT owners.id, plugin, alias, context, key, value, binary_data, private_data, lifetime, ttl_seconds, created, last_written, last_read, "
       "(lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?9) "
       "FROM entries JOIN owners ON owners.id = entries.owner_id "
       "WHERE (?1 = 0 OR plugin = ?2) AND (?3 = 0 OR alias = ?4) AND (?5 = 0 OR context = ?6) AND (?7 = 0 OR key = ?8) "
       "AND (?10 = 1 OR NOT (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?9)) "
       "ORDER BY plugin, alias, context, key"},
      {&admin_delete_,
       "DELETE FROM entries WHERE owner_id IN (SELECT id FROM owners WHERE (?1 = 0 OR plugin = ?2) AND (?3 = 0 OR alias = ?4)) "
       "AND (?5 = 0 OR context = ?6) AND (?7 = 0 OR key = ?8)"},
      {&admin_drop_empty_owners_, "DELETE FROM owners WHERE NOT EXISTS (SELECT 1 FROM entries WHERE entries.owner_id = owners.id)"},
      // No row: absent; 0: there and not expired; 1: expired.
      {&admin_entry_state_,
       "SELECT (lifetime = 1 AND max(last_written, coalesce(last_read, 0)) + coalesce(ttl_seconds, 2592000) <= ?4) FROM entries "
       "WHERE owner_id = ?1 AND context = ?2 AND key = ?3"},
      {&admin_delete_entry_, "DELETE FROM entries WHERE owner_id = ?1 AND context = ?2 AND key = ?3"},
      {&admin_move_entry_, "UPDATE entries SET owner_id = ?4, context = ?5, key = ?6 WHERE owner_id = ?1 AND context = ?2 AND key = ?3"},
      // An import: the entry exactly as given, times included.
      {&admin_put_,
       "INSERT INTO entries(owner_id, context, key, value, binary_data, private_data, lifetime, ttl_seconds, created, last_written, last_read) "
       "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11) "
       "ON CONFLICT(owner_id, context, key) DO UPDATE SET value = excluded.value, binary_data = excluded.binary_data, "
       "private_data = excluded.private_data, lifetime = excluded.lifetime, ttl_seconds = excluded.ttl_seconds, created = excluded.created, "
       "last_written = excluded.last_written, last_read = excluded.last_read"},
  };
  for (const statement &s : statements) {
    const int rc = sqlite3_prepare_v2(db_, s.sql, -1, s.target, nullptr);
    if (rc != SQLITE_OK) {
      error = last_error();
      return rc;
    }
  }
  return SQLITE_OK;
}

storage_admin_result storage_sqlite_backend::admin_failure(const std::string &what) const {
  const int rc = db_ ? sqlite3_errcode(db_) : SQLITE_ERROR;
  if (is_busy_code(rc)) {
    return storage_admin_result::make(admin_code::busy, what + ": " + get_filename() + " is locked by another process; nothing was changed, try again");
  }
  return storage_admin_result::make(admin_code::failed, what + ": " + last_error());
}

storage_admin_result storage_sqlite_backend::admin_open(const admin_open_mode mode, const bool dry_run) {
  if (db_ != nullptr && (!in_memory_ || dry_run)) {
    std::string error;
    if (prepare_admin_statements(error) != SQLITE_OK) return storage_admin_result::make(admin_code::failed, "could not prepare a statement: " + error);
    return storage_admin_result::success();
  }
  const std::string file = get_filename();
  bool exists = false;
  bool legacy = false;
  try {
    exists = boost::filesystem::exists(file) && !(boost::filesystem::is_regular_file(file) && boost::filesystem::file_size(file) == 0);
    legacy = !pending_legacy_file().empty();
  } catch (const std::exception &e) {
    return storage_admin_result::make(admin_code::failed,
                                      "could not look for " + file + ": " + utf8::utf8_from_native(e.what()) + storage_files::access_hint());
  }
  if (!exists && (mode == admin_open_mode::read || (mode == admin_open_mode::write_existing && !legacy))) {
    std::string message = "no database at " + file;
    if (!standalone_) {
      message += ": the agent has not stored anything yet, or it is elsewhere";
      // Something this process may not judge: see pending_legacy_file.
      if (!service_check_() && !path_->is_overridden("data-path")) {
        message += ". What an older version stored is brought over by the service: start it once";
      }
    }
    return storage_admin_result::make(admin_code::nothing_stored, message);
  }
  std::string error;
  if (!exists && dry_run) {
    if (open_database(":memory:", error) != open_result::ok)
      return storage_admin_result::make(admin_code::failed, "could not open a store in memory: " + error);
    in_memory_ = true;
    // Read, not renamed, and recorded nowhere but in the copy.
    import_legacy_file(false);
    if (prepare_admin_statements(error) != SQLITE_OK) return storage_admin_result::make(admin_code::failed, "could not prepare a statement: " + error);
    return storage_admin_result::success();
  }
  // A database that is not there is only created where the check above let
  // that through: to import an old file into, or when asked to.
  const access how = mode == admin_open_mode::read ? access::read : exists ? access::existing : access::create;
  const open_result result = open_database(file, error, how);
  switch (result) {
    case open_result::ok:
      break;
    case open_result::busy:
      return storage_admin_result::make(admin_code::busy, file + " is locked by another process; nothing was changed, try again (" + error + ")");
    case open_result::corrupt:
      return storage_admin_result::make(admin_code::failed, file + " is not a store this build can use (" + error +
                                                                "). It was left as it is" +
                                                                (standalone_ ? "." : "; the agent moves it aside the next time it opens it."));
    case open_result::newer:
      return storage_admin_result::make(admin_code::failed,
                                        file + " was written by a newer NSClient++ (" + error + "); use that version's nscp to work on it.");
    case open_result::failed:
    default:
      return storage_admin_result::make(admin_code::failed,
                                        "could not open " + file + ": " + error + (is_accessible(file) ? "" : storage_files::access_hint()));
  }
  in_memory_ = false;
  // A write goes into what the agent would see: an old file store still
  // waiting to be imported goes in first, exactly as the agent's first open
  // would do it, or it would later be imported on top of this change.
  if (mode != admin_open_mode::read) import_legacy_file(true);
  if (prepare_admin_statements(error) != SQLITE_OK) {
    const storage_admin_result failure = storage_admin_result::make(admin_code::failed, "could not prepare a statement: " + error);
    close_database();
    return failure;
  }
  return storage_admin_result::success();
}

bool storage_sqlite_backend::admin_select_rows(const storage_selection &selection, const bool include_expired, const std::int64_t now,
                                               std::vector<admin_row> &rows) {
  statement_use use(admin_select_);
  bind_selection(admin_select_, selection);
  sqlite3_bind_int64(admin_select_, 9, now);
  sqlite3_bind_int(admin_select_, 10, include_expired ? 1 : 0);
  for (;;) {
    const int rc = sqlite3_step(admin_select_);
    if (rc == SQLITE_DONE) return true;
    if (rc != SQLITE_ROW) return false;
    admin_row row;
    row.owner_id = sqlite3_column_int64(admin_select_, 0);
    row.record.plugin = column_text(admin_select_, 1);
    row.record.alias = column_text(admin_select_, 2);
    PB::Storage::Storage_Entry &e = row.record.entry;
    e.set_context(column_text(admin_select_, 3));
    e.set_key(column_text(admin_select_, 4));
    e.set_value(column_blob(admin_select_, 5));
    e.set_binary_data(sqlite3_column_int(admin_select_, 6) != 0);
    e.set_private_data(sqlite3_column_int(admin_select_, 7) != 0);
    if (sqlite3_column_int(admin_select_, 8) == kTransient) {
      e.set_lifetime(PB::Storage::Storage_Entry::TRANSIENT);
      const std::int64_t ttl = sqlite3_column_type(admin_select_, 9) == SQLITE_NULL ? 0 : sqlite3_column_int64(admin_select_, 9);
      e.set_ttl_seconds(ttl > 0 ? ttl : default_ttl_seconds);
    }
    e.set_created(sqlite3_column_int64(admin_select_, 10));
    e.set_last_written(sqlite3_column_int64(admin_select_, 11));
    e.set_last_read(sqlite3_column_type(admin_select_, 12) == SQLITE_NULL ? 0 : sqlite3_column_int64(admin_select_, 12));
    e.set_expires(storage_expires_at(e));
    row.record.expired = sqlite3_column_int(admin_select_, 13) != 0;
    rows.push_back(row);
  }
}

bool storage_sqlite_backend::admin_entry_state(const std::int64_t owner_id, const std::string &context, const std::string &key, const std::int64_t now,
                                               entry_state &state) {
  statement_use use(admin_entry_state_);
  sqlite3_bind_int64(admin_entry_state_, 1, owner_id);
  bind_text(admin_entry_state_, 2, context);
  bind_text(admin_entry_state_, 3, key);
  sqlite3_bind_int64(admin_entry_state_, 4, now);
  const int rc = sqlite3_step(admin_entry_state_);
  if (rc == SQLITE_DONE) {
    state = entry_state::absent;
    return true;
  }
  if (rc != SQLITE_ROW) return false;
  state = sqlite3_column_int(admin_entry_state_, 0) != 0 ? entry_state::expired : entry_state::live;
  return true;
}

bool storage_sqlite_backend::admin_delete_one(const std::int64_t owner_id, const std::string &context, const std::string &key) {
  statement_use use(admin_delete_entry_);
  sqlite3_bind_int64(admin_delete_entry_, 1, owner_id);
  bind_text(admin_delete_entry_, 2, context);
  bind_text(admin_delete_entry_, 3, key);
  return sqlite3_step(admin_delete_entry_) == SQLITE_DONE;
}

bool storage_sqlite_backend::admin_drop_empty_owners(std::size_t &removed) {
  statement_use use(admin_drop_empty_owners_);
  if (sqlite3_step(admin_drop_empty_owners_) != SQLITE_DONE) return false;
  removed += static_cast<std::size_t>(sqlite3_changes(db_));
  return true;
}

bool storage_sqlite_backend::admin_pending_legacy(record_list &records, std::string &warning) {
  std::string legacy;
  try {
    legacy = pending_legacy_file();
    if (legacy.empty()) return true;
  } catch (const std::exception &e) {
    warning = "could not look for an older agent's nsclient.db: " + utf8::utf8_from_native(e.what());
    return true;
  }
  if (db_ != nullptr) {
    std::string imported_from;
    bool found = false;
    if (!read_meta("imported_from", imported_from, found)) return false;
    if (found) return true;
  }
  storage_file_backend reader(path_, logger_, legacy_file_, legacy_file_ + ".tmp");
  const storage_file_backend::read_status read = reader.read();
  if (read == storage_file_backend::read_status::missing) return true;
  if (read != storage_file_backend::read_status::complete) {
    warning = legacy + " could not be read to the end: only what could be read is shown";
  }
  record_list found;
  reader.for_each([&](const std::string &name, const PB::Storage::Storage_Entry &entry) {
    storage_record r;
    r.alias = name;
    r.entry.CopyFrom(entry);
    found.push_back(r);
  });
  if (!found.empty() && warning.empty()) {
    warning = "entries marked as imported are in " + legacy + ", which the agent imports the next time it opens the store";
  }
  records.insert(records.end(), found.begin(), found.end());
  return true;
}

storage_admin_result storage_sqlite_backend::admin_list(const storage_selection &selection, const bool include_expired, record_list &records) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return storage_admin_result::make(admin_code::failed, "could not get the storage mutex");
  const storage_admin_result opened = admin_open(admin_open_mode::read);
  if (!opened.ok() && opened.code != admin_code::nothing_stored) return opened;

  record_list found;
  if (opened.ok()) {
    // A read of its own, so the rows come from one snapshot. No BEGIN
    // IMMEDIATE: a list takes no write lock and never waits for the agent.
    if (!exec("BEGIN")) return admin_failure("could not read " + get_filename());
    std::vector<admin_row> rows;
    const bool ok = admin_select_rows(selection, include_expired, now(), rows);
    const storage_admin_result failure = ok ? storage_admin_result::success() : admin_failure("could not read " + get_filename());
    sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    if (!ok) return failure;
    for (const admin_row &row : rows) found.push_back(row.record);
  }
  // An old nsclient.db the agent has not imported yet: shown as it will be,
  // without importing it here.
  record_list pending;
  std::string warning;
  if (!admin_pending_legacy(pending, warning)) return admin_failure("could not read " + get_filename());
  if (!opened.ok() && pending.empty() && warning.empty()) return opened;
  for (const storage_record &r : pending) {
    if (!selection.matches(r.plugin, r.alias, r.entry.context(), r.entry.key(), false)) continue;
    // The import writes over what an unresolved owner of that name has.
    found.erase(std::remove_if(found.begin(), found.end(),
                               [&r](const storage_record &o) {
                                 return o.plugin == r.plugin && o.alias == r.alias && o.entry.context() == r.entry.context() && o.entry.key() == r.entry.key();
                               }),
                found.end());
    found.push_back(r);
  }
  if (!pending.empty()) {
    std::stable_sort(found.begin(), found.end(), [](const storage_record &a, const storage_record &b) {
      if (a.plugin != b.plugin) return a.plugin < b.plugin;
      if (a.alias != b.alias) return a.alias < b.alias;
      if (a.entry.context() != b.entry.context()) return a.entry.context() < b.entry.context();
      return a.entry.key() < b.entry.key();
    });
  }
  records.insert(records.end(), found.begin(), found.end());
  storage_admin_result result;
  result.message = warning;
  return result;
}

storage_admin_result storage_sqlite_backend::admin_delete(const storage_selection &selection, const bool dry_run, storage_change_report &report) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return storage_admin_result::make(admin_code::failed, "could not get the storage mutex");
  const storage_admin_result opened = admin_open(admin_open_mode::write_existing, dry_run);
  if (!opened.ok()) return opened;
  sqlite_operation op(*this);
  if (!op.begin()) return admin_failure("could not start a transaction");
  std::vector<admin_row> rows;
  if (!admin_select_rows(selection, true, now(), rows)) return admin_failure("could not read the entries to delete");
  for (const admin_row &row : rows) {
    if (row.record.expired) {
      report.expired++;
    } else {
      report.changed++;
    }
  }
  {
    statement_use use(admin_delete_);
    bind_selection(admin_delete_, selection);
    if (sqlite3_step(admin_delete_) != SQLITE_DONE) return admin_failure("could not delete");
  }
  if (!admin_drop_empty_owners(report.owners_removed)) return admin_failure("could not delete the owners left with nothing");
  if (dry_run) {
    op.rollback();
    return storage_admin_result::success();
  }
  if (!op.commit()) return admin_failure("could not commit the delete");
  refresh_unresolved();
  return storage_admin_result::success();
}

storage_admin_result storage_sqlite_backend::admin_move(const storage_move &request, const bool dry_run, storage_change_report &report) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return storage_admin_result::make(admin_code::failed, "could not get the storage mutex");
  const storage_admin_result opened = admin_open(admin_open_mode::write_existing, dry_run);
  if (!opened.ok()) return opened;
  const std::int64_t t = now();
  sqlite_operation op(*this);
  if (!op.begin()) return admin_failure("could not start a transaction");
  std::vector<admin_row> rows;
  if (!admin_select_rows(request.from, false, t, rows)) return admin_failure("could not read the entries to move");
  if (rows.empty()) return storage_admin_result::make(admin_code::refused, "nothing is stored under that selection");
  const admin_row &first = rows.front();
  for (const admin_row &row : rows) {
    if (row.owner_id != first.owner_id) {
      return storage_admin_result::make(
          admin_code::refused, "the selection matches more than one owner (" + describe_owner(first.record.plugin, first.record.alias, false) + ", " +
                                   describe_owner(row.record.plugin, row.record.alias, false) + ", ...): name the one to rename with --plugin and --alias");
    }
  }
  const std::int64_t source_id = first.owner_id;
  const std::string target_plugin = request.to_plugin ? request.to_plugin.value() : first.record.plugin;
  const std::string target_alias = request.to_alias ? request.to_alias.value() : first.record.alias;
  std::int64_t target_id = 0;
  if (!find_or_add_raw_owner(target_plugin, target_alias, target_id)) return admin_failure("could not find or add the target owner");

  // Every target looked at before anything moves, so a refusal changes
  // nothing and names every conflict.
  std::vector<entry_state> states;
  for (const admin_row &row : rows) {
    const std::string &context = request.to_context ? request.to_context.value() : row.record.entry.context();
    const std::string &key = request.to_key ? request.to_key.value() : row.record.entry.key();
    if (target_id == source_id && context == row.record.entry.context() && key == row.record.entry.key()) {
      return storage_admin_result::make(admin_code::refused, "the target is the entry itself: nothing to rename");
    }
    entry_state state = entry_state::absent;
    if (!admin_entry_state(target_id, context, key, t, state)) return admin_failure("could not look at the target");
    if (state == entry_state::live) report.conflicts.push_back(entry_name(target_plugin, target_alias, context, key));
    states.push_back(state);
  }
  if (!report.conflicts.empty() && request.on_conflict == conflict_policy::refuse) {
    return storage_admin_result::make(admin_code::refused, str::xtos(report.conflicts.size()) +
                                                               " of the entries to move are already stored under the target: nothing was changed. "
                                                               "--merge keeps those, --overwrite replaces them");
  }
  for (std::size_t i = 0; i < rows.size(); i++) {
    const storage_record &r = rows[i].record;
    const std::string &context = request.to_context ? request.to_context.value() : r.entry.context();
    const std::string &key = request.to_key ? request.to_key.value() : r.entry.key();
    if (states[i] == entry_state::live && request.on_conflict == conflict_policy::keep_target) {
      if (!admin_delete_one(source_id, r.entry.context(), r.entry.key())) return admin_failure("could not drop an entry the target kept");
      report.kept++;
      continue;
    }
    if (states[i] != entry_state::absent) {
      if (!admin_delete_one(target_id, context, key)) return admin_failure("could not replace an entry");
      if (states[i] == entry_state::live) report.replaced++;
    }
    {
      statement_use use(admin_move_entry_);
      sqlite3_bind_int64(admin_move_entry_, 1, source_id);
      bind_text(admin_move_entry_, 2, r.entry.context());
      bind_text(admin_move_entry_, 3, r.entry.key());
      sqlite3_bind_int64(admin_move_entry_, 4, target_id);
      bind_text(admin_move_entry_, 5, context);
      bind_text(admin_move_entry_, 6, key);
      if (sqlite3_step(admin_move_entry_) != SQLITE_DONE) return admin_failure("could not move an entry");
    }
    report.changed++;
  }
  // What the source had that has expired is gone anyway; deleting it lets an
  // owner that has nothing left go too.
  if (!drop_expired_of(source_id, t)) return admin_failure("could not delete expired entries");
  report.expired += static_cast<std::size_t>(sqlite3_changes(db_));
  if (!admin_drop_empty_owners(report.owners_removed)) return admin_failure("could not delete the owners left with nothing");
  if (dry_run) {
    op.rollback();
    return storage_admin_result::success();
  }
  if (!op.commit()) return admin_failure("could not commit the rename");
  refresh_unresolved();
  return storage_admin_result::success();
}

storage_admin_result storage_sqlite_backend::admin_import(const record_list &records, const conflict_policy on_conflict, const bool create,
                                                          const bool dry_run, storage_change_report &report) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return storage_admin_result::make(admin_code::failed, "could not get the storage mutex");
  const std::int64_t t = now();
  const storage_admin_result opened = admin_open(create ? admin_open_mode::create : admin_open_mode::write_existing, dry_run);
  if (!opened.ok()) return opened;
  sqlite_operation op(*this);
  if (!op.begin()) return admin_failure("could not start a transaction");
  std::map<std::pair<std::string, std::string>, std::int64_t> owners;
  struct planned {
    const storage_record *record;
    std::int64_t owner_id;
    entry_state state;
  };
  std::vector<planned> plan;
  for (const storage_record &r : records) {
    PB::Storage::Storage_Entry e = r.entry;
    if (e.last_written() <= 0) e.set_last_written(t);
    const std::int64_t expires = storage_expires_at(e);
    if (expires != 0 && expires <= t) {
      report.expired++;
      continue;
    }
    const std::pair<std::string, std::string> owner(r.plugin, r.alias);
    std::int64_t owner_id = 0;
    const auto cached = owners.find(owner);
    if (cached != owners.end()) {
      owner_id = cached->second;
    } else {
      if (!find_or_add_raw_owner(r.plugin, r.alias, owner_id)) return admin_failure("could not find or add an owner");
      owners[owner] = owner_id;
    }
    entry_state state = entry_state::absent;
    if (!admin_entry_state(owner_id, r.entry.context(), r.entry.key(), t, state)) return admin_failure("could not look at an entry");
    if (state == entry_state::live) report.conflicts.push_back(entry_name(r.plugin, r.alias, r.entry.context(), r.entry.key()));
    plan.push_back(planned{&r, owner_id, state});
  }
  if (!report.conflicts.empty() && on_conflict == conflict_policy::refuse) {
    return storage_admin_result::make(admin_code::refused, str::xtos(report.conflicts.size()) + " of the entries are stored already: nothing was imported");
  }
  for (const planned &p : plan) {
    // Looked at again: an earlier record of the same import may have put it.
    entry_state state = p.state;
    if (!admin_entry_state(p.owner_id, p.record->entry.context(), p.record->entry.key(), t, state)) return admin_failure("could not look at an entry");
    if (state == entry_state::live && on_conflict == conflict_policy::keep_target) {
      report.kept++;
      continue;
    }
    if (state == entry_state::live) report.replaced++;
    const PB::Storage::Storage_Entry &e = p.record->entry;
    const std::int64_t written = e.last_written() > 0 ? e.last_written() : t;
    const std::int64_t created = e.created() > 0 ? e.created() : written;
    statement_use use(admin_put_);
    sqlite3_bind_int64(admin_put_, 1, p.owner_id);
    bind_text(admin_put_, 2, e.context());
    bind_text(admin_put_, 3, e.key());
    bind_blob(admin_put_, 4, e.value());
    sqlite3_bind_int(admin_put_, 5, e.binary_data() ? 1 : 0);
    sqlite3_bind_int(admin_put_, 6, e.private_data() ? 1 : 0);
    if (e.lifetime() == PB::Storage::Storage_Entry::TRANSIENT) {
      sqlite3_bind_int(admin_put_, 7, kTransient);
      sqlite3_bind_int64(admin_put_, 8, e.ttl_seconds() > 0 ? e.ttl_seconds() : default_ttl_seconds);
    } else {
      sqlite3_bind_int(admin_put_, 7, kPersistent);
      sqlite3_bind_null(admin_put_, 8);
    }
    sqlite3_bind_int64(admin_put_, 9, created);
    sqlite3_bind_int64(admin_put_, 10, written);
    if (e.last_read() > 0) {
      sqlite3_bind_int64(admin_put_, 11, e.last_read());
    } else {
      sqlite3_bind_null(admin_put_, 11);
    }
    if (sqlite3_step(admin_put_) != SQLITE_DONE) return admin_failure("could not store " + entry_name(p.record->plugin, p.record->alias, e.context(), e.key()));
    report.changed++;
  }
  // An owner added for records that were all kept out has nothing.
  if (!admin_drop_empty_owners(report.owners_removed)) return admin_failure("could not delete the owners left with nothing");
  if (dry_run) {
    op.rollback();
    return storage_admin_result::success();
  }
  if (!op.commit()) return admin_failure("could not commit the import");
  // Entries imported under an owner known by name only are adopted by the
  // module of that name, as an import of nsclient.db is.
  refresh_unresolved();
  return storage_admin_result::success();
}

storage_admin_result storage_sqlite_backend::admin_prune(const bool dry_run, storage_change_report &report) {
  boost::unique_lock<boost::recursive_timed_mutex> lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!lock.owns_lock()) return storage_admin_result::make(admin_code::failed, "could not get the storage mutex");
  const storage_admin_result opened = admin_open(admin_open_mode::write_existing, dry_run);
  if (!opened.ok()) return opened;
  sqlite_operation op(*this);
  if (!op.begin()) return admin_failure("could not start a transaction");
  {
    statement_use use(prune_entries_);
    sqlite3_bind_int64(prune_entries_, 1, now());
    if (sqlite3_step(prune_entries_) != SQLITE_DONE) return admin_failure("could not delete expired entries");
    report.changed = static_cast<std::size_t>(sqlite3_changes(db_));
  }
  if (!admin_drop_empty_owners(report.owners_removed)) return admin_failure("could not delete the owners left with nothing");
  if (dry_run) {
    op.rollback();
    return storage_admin_result::success();
  }
  if (!op.commit()) return admin_failure("could not commit the prune");
  return storage_admin_result::success();
}

}  // namespace core
}  // namespace nsclient

#endif
