// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// What the build has to guarantee about the SQLite it resolved - the
// amalgamation on Windows, the system library elsewhere - before anything is
// written on top of it. No project code is under test here.

#include <gtest/gtest.h>
#include <sqlite3.h>

#include <boost/filesystem.hpp>

#include <string>

namespace {

// A database in a directory of its own, removed with everything SQLite put
// next to it (-wal, -shm, -journal).
struct scratch_db {
  boost::filesystem::path dir;
  sqlite3 *db;

  scratch_db() : dir(boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-sqlite-%%%%-%%%%-%%%%")), db(nullptr) {
    boost::filesystem::create_directories(dir);
  }
  ~scratch_db() {
    close();
    boost::system::error_code ec;
    boost::filesystem::remove_all(dir, ec);
  }
  std::string file() const { return (dir / "store.sqlite3").string(); }
  int open() { return sqlite3_open_v2(file().c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr); }
  void close() {
    if (db != nullptr) {
      sqlite3_close(db);
      db = nullptr;
    }
  }
  int exec(const std::string &sql) const { return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr); }
  // The first column of the first row, or what went wrong.
  std::string scalar(const std::string &sql) const {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
      return std::string("prepare failed: ") + sqlite3_errmsg(db);
    }
    std::string ret = "no row";
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *text = sqlite3_column_text(stmt, 0);
      ret = text == nullptr ? "NULL" : reinterpret_cast<const char *>(text);
    }
    sqlite3_finalize(stmt);
    return ret;
  }
};

}  // namespace

TEST(sqlite, the_library_that_runs_is_new_enough_for_upsert) {
  // 3.24.0, the floor build/cmake/FindSQLite.cmake enforces on the header at
  // configure. This asks the library that was actually loaded, which is not
  // always the header's version and need not be: on macOS the header comes
  // from the Xcode SDK and the library from the OS, and on Linux a runtime
  // package is updated without its -dev package. Any pair above the floor
  // works, so only the floor is asserted; both are printed for whoever reads
  // a failure further down.
  RecordProperty("sqlite_header_version", SQLITE_VERSION);
  RecordProperty("sqlite_library_version", sqlite3_libversion());
  EXPECT_GE(sqlite3_libversion_number(), 3024000) << "header " << SQLITE_VERSION << ", library " << sqlite3_libversion();
}

TEST(sqlite, is_thread_safe) {
  // The store is reached from every plugin's threads; a library built with
  // SQLITE_THREADSAFE=0 has no mutexes at all.
  EXPECT_NE(sqlite3_threadsafe(), 0);
}

TEST(sqlite, upsert_replaces_a_row) {
  scratch_db s;
  ASSERT_EQ(s.open(), SQLITE_OK);
  ASSERT_EQ(s.exec("CREATE TABLE entries(k TEXT PRIMARY KEY, v TEXT NOT NULL)"), SQLITE_OK);
  ASSERT_EQ(s.exec("INSERT INTO entries(k, v) VALUES('a', '1') ON CONFLICT(k) DO UPDATE SET v = excluded.v"), SQLITE_OK);
  ASSERT_EQ(s.exec("INSERT INTO entries(k, v) VALUES('a', '2') ON CONFLICT(k) DO UPDATE SET v = excluded.v"), SQLITE_OK);
  EXPECT_EQ(s.scalar("SELECT v FROM entries WHERE k = 'a'"), "2");
  EXPECT_EQ(s.scalar("SELECT count(*) FROM entries"), "1");
}

TEST(sqlite, a_file_database_takes_wal_mode) {
  scratch_db s;
  ASSERT_EQ(s.open(), SQLITE_OK);
  // Answers with the mode it ended up in, which is not "wal" where the
  // platform layer cannot provide the shared memory WAL needs.
  EXPECT_EQ(s.scalar("PRAGMA journal_mode=WAL"), "wal");
}

TEST(sqlite, a_transaction_commits_and_rolls_back) {
  scratch_db s;
  ASSERT_EQ(s.open(), SQLITE_OK);
  ASSERT_EQ(s.scalar("PRAGMA journal_mode=WAL"), "wal");
  ASSERT_EQ(s.exec("CREATE TABLE entries(k TEXT PRIMARY KEY, v TEXT NOT NULL)"), SQLITE_OK);

  ASSERT_EQ(s.exec("BEGIN IMMEDIATE"), SQLITE_OK);
  ASSERT_EQ(s.exec("INSERT INTO entries(k, v) VALUES('kept', '1')"), SQLITE_OK);
  ASSERT_EQ(s.exec("COMMIT"), SQLITE_OK);

  ASSERT_EQ(s.exec("BEGIN IMMEDIATE"), SQLITE_OK);
  ASSERT_EQ(s.exec("INSERT INTO entries(k, v) VALUES('dropped', '1')"), SQLITE_OK);
  ASSERT_EQ(s.exec("ROLLBACK"), SQLITE_OK);

  EXPECT_EQ(s.scalar("SELECT count(*) FROM entries"), "1");
}

TEST(sqlite, what_was_committed_is_there_after_a_reopen) {
  scratch_db s;
  ASSERT_EQ(s.open(), SQLITE_OK);
  ASSERT_EQ(s.scalar("PRAGMA journal_mode=WAL"), "wal");
  ASSERT_EQ(s.exec("CREATE TABLE entries(k TEXT PRIMARY KEY, v TEXT NOT NULL)"), SQLITE_OK);
  ASSERT_EQ(s.exec("INSERT INTO entries(k, v) VALUES('a', 'still here')"), SQLITE_OK);
  s.close();

  ASSERT_EQ(s.open(), SQLITE_OK);
  EXPECT_EQ(s.scalar("SELECT v FROM entries WHERE k = 'a'"), "still here");
}

TEST(sqlite, a_second_connection_sees_a_commit) {
  // What lets `nscp storage` change a store a running agent has open.
  scratch_db writer;
  ASSERT_EQ(writer.open(), SQLITE_OK);
  ASSERT_EQ(writer.scalar("PRAGMA journal_mode=WAL"), "wal");
  ASSERT_EQ(writer.exec("CREATE TABLE entries(k TEXT PRIMARY KEY, v TEXT NOT NULL)"), SQLITE_OK);

  sqlite3 *reader = nullptr;
  ASSERT_EQ(sqlite3_open_v2(writer.file().c_str(), &reader, SQLITE_OPEN_READWRITE, nullptr), SQLITE_OK);
  ASSERT_EQ(writer.exec("INSERT INTO entries(k, v) VALUES('a', '1')"), SQLITE_OK);

  sqlite3_stmt *stmt = nullptr;
  ASSERT_EQ(sqlite3_prepare_v2(reader, "SELECT count(*) FROM entries", -1, &stmt, nullptr), SQLITE_OK);
  ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
  EXPECT_EQ(sqlite3_column_int(stmt, 0), 1);
  sqlite3_finalize(stmt);
  sqlite3_close(reader);
}
