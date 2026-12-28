// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// `nscp storage`: the administrative operations of both stores
// (storage_admin), the export format, and the command line itself, driven
// without a process. Each operation runs on a store object of its own, as the
// command does from a process of its own beside the agent.

#include "storage_cli.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/filesystem.hpp>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <nscapi/protobuf/storage.hpp>
#include <sstream>
#include <string>
#include <vector>

#include "path_manager.hpp"
#include "storage_admin.hpp"
#include "storage_export.hpp"
#include "storage_file_backend.hpp"
#include "storage_test_helpers.hpp"
#ifdef NSCP_HAVE_SQLITE
#include <sqlite3.h>

#include "storage_sqlite_backend.hpp"
#endif
#ifndef WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using nsclient::core::conflict_policy;
using nsclient::core::record_list;
using nsclient::core::storage_admin;
using nsclient::core::storage_admin_result;
using nsclient::core::storage_backend;
using nsclient::core::storage_change_report;
using nsclient::core::storage_move;
using nsclient::core::storage_owner;
using nsclient::core::storage_record;
using nsclient::core::storage_selection;
using storage_test::make_entry;
using storage_test::recording_logger;
typedef storage_admin_result::code_type code;
namespace cli = nsclient::core::storage_cli;

// owner|context|key=value for every record, in order.
std::vector<std::string> flat(const record_list &records) {
  std::vector<std::string> ret;
  for (const storage_record &r : records) ret.push_back(r.plugin + ":" + r.alias + "|" + r.entry.context() + "|" + r.entry.key() + "=" + r.entry.value());
  return ret;
}

PB::Storage::Storage_Entry transient(const std::string &context, const std::string &key, const std::string &value, std::int64_t ttl) {
  PB::Storage::Storage_Entry e = make_entry(context, key, value);
  e.set_lifetime(PB::Storage::Storage_Entry::TRANSIENT);
  e.set_ttl_seconds(ttl);
  return e;
}

storage_selection pick(const char *plugin, const char *alias = nullptr, const char *context = nullptr, const char *key = nullptr) {
  storage_selection s;
  if (plugin) s.plugin = std::string(plugin);
  if (alias) s.alias = std::string(alias);
  if (context) s.context = std::string(context);
  if (key) s.key = std::string(key);
  return s;
}

class storage_dir {
 protected:
  boost::filesystem::path dir_;
  std::shared_ptr<recording_logger> logger_;
  nsclient::core::path_instance path_;

  void make_dir() {
    dir_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-storage-cli-%%%%-%%%%-%%%%");
    boost::filesystem::create_directories(dir_);
    logger_ = std::make_shared<recording_logger>();
    path_ = std::make_shared<nsclient::core::path_manager>(logger_);
    path_->set_overrides({{"data-path", dir_.string()}, {"storage-path", dir_.string()}});
  }
  void remove_dir() {
    boost::system::error_code ec;
    boost::filesystem::remove_all(dir_, ec);
  }
  std::vector<std::string> files() const {
    std::vector<std::string> ret;
    for (boost::filesystem::directory_iterator it(dir_), end; it != end; ++it) ret.push_back(it->path().filename().string());
    std::sort(ret.begin(), ret.end());
    return ret;
  }
};

// ===== both stores ===========================================================

// A store object, as one process (the agent, or one run of the command)
// holds it: both interfaces of the one backend.
struct store_handle {
  std::unique_ptr<storage_backend> backend;
  storage_admin *admin = nullptr;
};

class StorageAdminTest : public ::testing::TestWithParam<std::string>, protected storage_dir {
 protected:
  void SetUp() override { make_dir(); }
  void TearDown() override { remove_dir(); }

  bool is_file() const { return GetParam() == "file"; }

  store_handle open() {
    store_handle h;
#ifdef NSCP_HAVE_SQLITE
    if (GetParam() == "sqlite") {
      auto *b = new nsclient::core::storage_sqlite_backend(path_, logger_);
      h.backend.reset(b);
      h.admin = b;
    }
#endif
    if (!h.backend) {
      auto *b = new nsclient::core::storage_file_backend(path_, logger_);
      h.backend.reset(b);
      h.admin = b;
    }
    h.backend->load();
    return h;
  }
  // What an agent stores, and keeps when it stops.
  void seed(const std::vector<std::pair<storage_owner, PB::Storage::Storage_Entry>> &entries) {
    store_handle agent = open();
    for (const auto &e : entries) ASSERT_TRUE(agent.backend->put(e.first, e.second));
    ASSERT_TRUE(agent.backend->save());
  }
  void seed_default() {
    seed({{storage_owner("WEBServer", ""), make_entry("web.sessions", "sessions", "s")},
          {storage_owner("CheckLogFile", "logs_a"), make_entry("logfile.bookmarks", "/var/log/a", "100")},
          {storage_owner("CheckLogFile", "logs_a"), make_entry("logfile.bookmarks", "/var/log/b", "200")},
          {storage_owner("CheckLogFile", "logs_a"), make_entry("other", "k", "v")},
          {storage_owner("CheckLogFile", "logs_b"), make_entry("logfile.bookmarks", "/var/log/a", "300")}});
  }
  // How the owner reads in this store: the file store knows one name.
  std::string owner(const std::string &plugin, const std::string &alias) const {
    return is_file() ? ":" + storage_owner(plugin, alias).name() : plugin + ":" + alias;
  }
  record_list list(const storage_selection &selection = storage_selection()) {
    store_handle cli = open();
    record_list records;
    const storage_admin_result r = cli.admin->admin_list(selection, false, records);
    EXPECT_TRUE(r.ok()) << r.message;
    return records;
  }
  std::map<std::string, std::string> read_as(const storage_owner &o, const std::string &context) {
    store_handle agent = open();
    storage_backend::entry_list entries;
    EXPECT_TRUE(agent.backend->try_get(o, context, std::string(), entries));
    return storage_test::as_map(entries);
  }
};

std::vector<std::string> admin_backends() {
  std::vector<std::string> ret{"file"};
#ifdef NSCP_HAVE_SQLITE
  ret.push_back("sqlite");
#endif
  return ret;
}

TEST_P(StorageAdminTest, nothing_stored_is_reported_and_creates_nothing) {
  store_handle cli = open();
  record_list records;
  EXPECT_EQ(code::nothing_stored, cli.admin->admin_list(storage_selection(), false, records).code);
  storage_change_report report;
  EXPECT_EQ(code::nothing_stored, cli.admin->admin_delete(pick("WEBServer"), false, report).code);
  storage_move move;
  move.from = pick("WEBServer");
  move.to_alias = std::string("x");
  EXPECT_EQ(code::nothing_stored, cli.admin->admin_move(move, false, report).code);
  const storage_admin_result pruned = cli.admin->admin_prune(false, report);
  EXPECT_TRUE(pruned.ok() || pruned.code == code::nothing_stored) << pruned.message;
  record_list one{storage_record{"WEBServer", "", make_entry("c", "k", "v")}};
  EXPECT_TRUE(cli.admin->admin_import(one, conflict_policy::keep_target, true, true, report).ok());
  EXPECT_EQ(1u, report.changed);
  cli.backend->close();
  EXPECT_TRUE(files().empty());
}

TEST_P(StorageAdminTest, list_selects_by_owner_context_and_key) {
  seed_default();
  EXPECT_EQ(5u, list().size());
  EXPECT_EQ((std::vector<std::string>{owner("CheckLogFile", "logs_a") + "|logfile.bookmarks|/var/log/a=100",
                                      owner("CheckLogFile", "logs_a") + "|logfile.bookmarks|/var/log/b=200", owner("CheckLogFile", "logs_a") + "|other|k=v"}),
            flat(list(pick("CheckLogFile", "logs_a"))));
  EXPECT_EQ((std::vector<std::string>{owner("CheckLogFile", "logs_a") + "|logfile.bookmarks|/var/log/b=200"}),
            flat(list(pick("CheckLogFile", "logs_a", "logfile.bookmarks", "/var/log/b"))));
  EXPECT_EQ((std::vector<std::string>{owner("WEBServer", "") + "|web.sessions|sessions=s"}), flat(list(pick("WEBServer"))));
  // A context, across owners.
  EXPECT_EQ(3u, list(pick(nullptr, nullptr, "logfile.bookmarks")).size());
}

TEST_P(StorageAdminTest, delete_works_at_owner_context_and_key_level_and_drops_empty_owners) {
  seed_default();
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_delete(pick("CheckLogFile", "logs_a", "logfile.bookmarks", "/var/log/a"), false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_EQ(0u, report.owners_removed);
  EXPECT_EQ(4u, list().size());
  report = storage_change_report();
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_delete(pick("CheckLogFile", "logs_a", "logfile.bookmarks"), false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  report = storage_change_report();
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_delete(pick("CheckLogFile", "logs_a"), false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_EQ(1u, report.owners_removed);
  std::vector<std::string> left = flat(list());
  std::sort(left.begin(), left.end());
  std::vector<std::string> expected{owner("CheckLogFile", "logs_b") + "|logfile.bookmarks|/var/log/a=300", owner("WEBServer", "") + "|web.sessions|sessions=s"};
  std::sort(expected.begin(), expected.end());
  EXPECT_EQ(expected, left);
  // What is left is what the modules read.
  EXPECT_EQ((std::map<std::string, std::string>{{"sessions", "s"}}), read_as(storage_owner("WEBServer", ""), "web.sessions"));
  EXPECT_TRUE(read_as(storage_owner("CheckLogFile", "logs_a"), "other").empty());
}

TEST_P(StorageAdminTest, a_dry_run_changes_nothing) {
  seed_default();
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_delete(pick(nullptr, nullptr, "logfile.bookmarks"), true, report).ok());
  }
  EXPECT_EQ(3u, report.changed);
  EXPECT_EQ(1u, report.owners_removed);
  storage_move move;
  move.from = pick("WEBServer");
  move.to_plugin = std::string("Other");
  report = storage_change_report();
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, true, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  report = storage_change_report();
  {
    store_handle cli = open();
    record_list one{storage_record{"New", "", make_entry("c", "k", "v")}};
    ASSERT_TRUE(cli.admin->admin_import(one, conflict_policy::keep_target, true, true, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_EQ(5u, list().size());
}

TEST_P(StorageAdminTest, renaming_an_alias_moves_its_entries_to_the_new_alias) {
  seed_default();
  storage_move move;
  move.from = pick("CheckLogFile", "logs_a");
  move.to_alias = std::string("app_logs");
  storage_change_report report;
  {
    store_handle cli = open();
    const storage_admin_result r = cli.admin->admin_move(move, false, report);
    ASSERT_TRUE(r.ok()) << r.message;
  }
  EXPECT_EQ(3u, report.changed);
  EXPECT_EQ(1u, report.owners_removed);
  EXPECT_TRUE(list(pick("CheckLogFile", "logs_a")).empty());
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "100"}, {"/var/log/b", "200"}}),
            read_as(storage_owner("CheckLogFile", "app_logs"), "logfile.bookmarks"));
  // The other instance is untouched.
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "300"}}), read_as(storage_owner("CheckLogFile", "logs_b"), "logfile.bookmarks"));
}

TEST_P(StorageAdminTest, a_rename_onto_entries_already_there_is_refused_merged_or_overwritten) {
  seed_default();
  storage_move move;
  move.from = pick("CheckLogFile", "logs_a");
  move.to_alias = std::string("logs_b");
  storage_change_report report;
  {
    store_handle cli = open();
    EXPECT_EQ(code::refused, cli.admin->admin_move(move, false, report).code);
  }
  ASSERT_EQ(1u, report.conflicts.size());
  EXPECT_EQ(5u, list().size());
  EXPECT_EQ(3u, list(pick("CheckLogFile", "logs_a")).size());

  move.on_conflict = conflict_policy::keep_target;
  report = storage_change_report();
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, true, report).ok());
  }
  EXPECT_EQ(2u, report.changed);
  EXPECT_EQ(1u, report.kept);

  move.on_conflict = conflict_policy::replace_target;
  report = storage_change_report();
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, true, report).ok());
  }
  EXPECT_EQ(3u, report.changed);
  EXPECT_EQ(1u, report.replaced);

  move.on_conflict = conflict_policy::keep_target;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, false, report).ok());
  }
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "300"}, {"/var/log/b", "200"}}),
            read_as(storage_owner("CheckLogFile", "logs_b"), "logfile.bookmarks"));
  EXPECT_TRUE(list(pick("CheckLogFile", "logs_a")).empty());
}

TEST_P(StorageAdminTest, an_overwriting_rename_replaces_the_target_entries) {
  seed_default();
  storage_move move;
  move.from = pick("CheckLogFile", "logs_a", "logfile.bookmarks");
  move.to_alias = std::string("logs_b");
  move.on_conflict = conflict_policy::replace_target;
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, false, report).ok());
  }
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "100"}, {"/var/log/b", "200"}}),
            read_as(storage_owner("CheckLogFile", "logs_b"), "logfile.bookmarks"));
  // Only the selected context moved: logs_a keeps the rest.
  EXPECT_EQ((std::map<std::string, std::string>{{"k", "v"}}), read_as(storage_owner("CheckLogFile", "logs_a"), "other"));
}

TEST_P(StorageAdminTest, a_context_and_a_key_can_be_renamed) {
  seed_default();
  storage_move move;
  move.from = pick("CheckLogFile", "logs_a", "logfile.bookmarks");
  move.to_context = std::string("bookmarks");
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, false, report).ok());
  }
  EXPECT_EQ(2u, report.changed);
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "100"}, {"/var/log/b", "200"}}), read_as(storage_owner("CheckLogFile", "logs_a"), "bookmarks"));
  move = storage_move();
  move.from = pick("CheckLogFile", "logs_a", "bookmarks", "/var/log/b");
  move.to_key = std::string("/var/log/c");
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_move(move, false, report).ok());
  }
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "100"}, {"/var/log/c", "200"}}), read_as(storage_owner("CheckLogFile", "logs_a"), "bookmarks"));
  // Onto itself: nothing to do.
  move.from = pick("CheckLogFile", "logs_a", "bookmarks", "/var/log/c");
  move.to_key = std::string("/var/log/c");
  {
    store_handle cli = open();
    EXPECT_EQ(code::refused, cli.admin->admin_move(move, false, report).code);
  }
}

TEST_P(StorageAdminTest, a_rename_of_a_selection_spanning_owners_is_refused) {
  seed_default();
  storage_move move;
  move.from = pick(nullptr, nullptr, "logfile.bookmarks");
  move.to_plugin = std::string("Other");
  storage_change_report report;
  {
    store_handle cli = open();
    const storage_admin_result r = cli.admin->admin_move(move, false, report);
    EXPECT_EQ(code::refused, r.code);
    EXPECT_NE(std::string::npos, r.message.find("more than one owner")) << r.message;
  }
  move.from = pick("Missing");
  {
    store_handle cli = open();
    EXPECT_EQ(code::refused, cli.admin->admin_move(move, false, report).code);
  }
  EXPECT_EQ(5u, list().size());
}

TEST_P(StorageAdminTest, an_import_keeps_what_is_stored_unless_told_to_replace_it) {
  seed_default();
  record_list records{storage_record{"WEBServer", "", make_entry("web.sessions", "sessions", "imported")},
                      storage_record{"WEBServer", "", make_entry("web.sessions", "new", "imported")}};
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_import(records, conflict_policy::keep_target, true, false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_EQ(1u, report.kept);
  EXPECT_EQ((std::map<std::string, std::string>{{"new", "imported"}, {"sessions", "s"}}), read_as(storage_owner("WEBServer", ""), "web.sessions"));

  report = storage_change_report();
  {
    store_handle cli = open();
    EXPECT_EQ(code::refused, cli.admin->admin_import(records, conflict_policy::refuse, true, false, report).code);
  }
  EXPECT_EQ(2u, report.conflicts.size());

  report = storage_change_report();
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_import(records, conflict_policy::replace_target, true, false, report).ok());
  }
  EXPECT_EQ(2u, report.changed);
  EXPECT_EQ(2u, report.replaced);
  EXPECT_EQ((std::map<std::string, std::string>{{"new", "imported"}, {"sessions", "imported"}}), read_as(storage_owner("WEBServer", ""), "web.sessions"));
}

TEST_P(StorageAdminTest, an_import_into_an_empty_store_creates_it) {
  record_list records{storage_record{"CheckLogFile", "logs_a", make_entry("logfile.bookmarks", "/var/log/a", "1")},
                      storage_record{"", "", make_entry("legacy.ctx", "k", "old")}};
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_import(records, conflict_policy::keep_target, true, false, report).ok());
  }
  EXPECT_EQ(2u, report.changed);
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "1"}}), read_as(storage_owner("CheckLogFile", "logs_a"), "logfile.bookmarks"));
  // The legacy owner, selected as plugin "" and alias "".
  EXPECT_EQ(1u, list(pick("", "")).size());
}

TEST_P(StorageAdminTest, an_entry_that_had_expired_where_it_was_exported_is_not_imported) {
  storage_record gone{"WEBServer", "", transient("web.sessions", "old", "x", 60)};
  gone.entry.set_last_written(1000);
  storage_record fresh{"WEBServer", "", transient("web.sessions", "new", "y", 3600)};
  storage_change_report report;
  {
    store_handle cli = open();
    ASSERT_TRUE(cli.admin->admin_import(record_list{gone, fresh}, conflict_policy::keep_target, true, false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_EQ(1u, report.expired);
  EXPECT_EQ((std::map<std::string, std::string>{{"new", "y"}}), read_as(storage_owner("WEBServer", ""), "web.sessions"));
}

TEST_P(StorageAdminTest, prune_reports_what_it_deleted) {
  seed_default();
  storage_change_report report;
  store_handle cli = open();
  const storage_admin_result r = cli.admin->admin_prune(false, report);
  ASSERT_TRUE(r.ok()) << r.message;
  EXPECT_EQ(0u, report.changed);
  if (is_file()) {
    EXPECT_NE(std::string::npos, r.message.find("nothing expires")) << r.message;
  }
}

TEST_P(StorageAdminTest, the_command_lists_exports_and_imports_through_the_store) {
  seed_default();
  // Export, delete everything, import it back: the modules read what they had.
  std::ostringstream exported;
  std::ostringstream err;
  std::istringstream nothing;
  {
    store_handle cli = open();
    cli::options opts;
    std::string error;
    ASSERT_TRUE(cli::parse({"export"}, opts, error)) << error;
    EXPECT_EQ(cli::exit_ok, cli::run(*cli.admin, opts, exported, err, nothing)) << err.str();
  }
  {
    store_handle cli = open();
    cli::options opts;
    std::string error;
    ASSERT_TRUE(cli::parse({"delete", "--all"}, opts, error)) << error;
    std::ostringstream out;
    EXPECT_EQ(cli::exit_ok, cli::run(*cli.admin, opts, out, err, nothing)) << err.str();
    EXPECT_NE(std::string::npos, out.str().find("Deleted 5 entries")) << out.str();
  }
  EXPECT_TRUE(list().empty());
  {
    store_handle cli = open();
    cli::options opts;
    std::string error;
    ASSERT_TRUE(cli::parse({"import", "--json"}, opts, error)) << error;
    std::istringstream in(exported.str());
    std::ostringstream out;
    EXPECT_EQ(cli::exit_ok, cli::run(*cli.admin, opts, out, err, in)) << err.str();
    EXPECT_NE(std::string::npos, out.str().find("\"imported\":5")) << out.str();
  }
  EXPECT_EQ((std::map<std::string, std::string>{{"/var/log/a", "100"}, {"/var/log/b", "200"}}),
            read_as(storage_owner("CheckLogFile", "logs_a"), "logfile.bookmarks"));
  EXPECT_EQ((std::map<std::string, std::string>{{"sessions", "s"}}), read_as(storage_owner("WEBServer", ""), "web.sessions"));
}

INSTANTIATE_TEST_SUITE_P(Backends, StorageAdminTest, ::testing::ValuesIn(admin_backends()),
                         [](const ::testing::TestParamInfo<std::string> &info) { return info.param; });

// ===== the file store ========================================================

class FileStoreAdminTest : public ::testing::Test, protected storage_dir {
 protected:
  void SetUp() override { make_dir(); }
  void TearDown() override { remove_dir(); }
};

// The file store keeps one name per owner, so a selection names one too.
TEST_F(FileStoreAdminTest, owners_are_selected_by_the_one_name_the_file_keeps) {
  EXPECT_TRUE(pick("WEBServer").matches_owner("", "WEBServer", true));
  EXPECT_TRUE(pick("CheckLogFile", "logs_a").matches_owner("", "logs_a", true));
  EXPECT_TRUE(pick(nullptr, "logs_a").matches_owner("", "logs_a", true));
  EXPECT_FALSE(pick("CheckLogFile").matches_owner("", "logs_a", true));
  EXPECT_TRUE(pick("", "").matches_owner("", "", true));
  EXPECT_FALSE(pick("", "").matches_owner("", "logs_a", true));
  // Everything here is known by name only.
  EXPECT_TRUE(pick("").matches_owner("", "logs_a", true));
  // ...while the SQLite store tells the parts apart.
  EXPECT_FALSE(pick("WEBServer").matches_owner("", "WEBServer", false));
  EXPECT_TRUE(pick("").matches_owner("", "WEBServer", false));
}

#ifndef WIN32
// The file is replaced by a new one, which has to be as usable to whoever the
// old one belonged to.
TEST_F(FileStoreAdminTest, a_file_that_was_named_keeps_its_owner_and_permissions) {
  const boost::filesystem::path file = dir_ / "other.db";
  storage_test::write_store_file(file, 2, {{"WEBServer", "c", "k", "v"}, {"CheckLogFile", "c", "k", "v"}});
  const bool root = ::geteuid() == 0;
  if (root) ASSERT_EQ(0, ::chown(file.string().c_str(), 65534, 65533));
  ASSERT_EQ(0, ::chmod(file.string().c_str(), 0640));

  storage_selection selection;
  selection.alias = std::string("WEBServer");
  storage_change_report report;
  const auto store = nsclient::core::storage_file_backend::standalone(path_, logger_, file.string());
  ASSERT_TRUE(store->admin_delete(selection, false, report).ok());
  EXPECT_EQ(1u, report.changed);
  struct stat st = {};
  ASSERT_EQ(0, ::stat(file.string().c_str(), &st));
  EXPECT_EQ(0640u, static_cast<unsigned>(st.st_mode & 0777));
  if (root) {
    EXPECT_EQ(65534u, st.st_uid);
    EXPECT_EQ(65533u, st.st_gid);
  }
}
#endif

TEST_F(FileStoreAdminTest, metadata_is_not_recorded_and_writes_do_not_reach_a_running_agent) {
  nsclient::core::storage_file_backend store(path_, logger_);
  EXPECT_FALSE(store.records_metadata());
  EXPECT_FALSE(store.writes_through());
  EXPECT_TRUE(store.owners_by_name());
  record_list records{storage_record{"CheckLogFile", "logs_a", transient("c", "k", "v", 3600)}};
  storage_change_report report;
  ASSERT_TRUE(store.admin_import(records, conflict_policy::keep_target, true, false, report).ok());
  nsclient::core::storage_file_backend again(path_, logger_);
  record_list listed;
  ASSERT_TRUE(again.admin_list(storage_selection(), false, listed).ok());
  ASSERT_EQ(1u, listed.size());
  EXPECT_EQ("", listed.front().plugin);
  EXPECT_EQ("logs_a", listed.front().alias);
  EXPECT_EQ(PB::Storage::Storage_Entry::PERSISTENT, listed.front().entry.lifetime());
  EXPECT_EQ(0, listed.front().entry.created());

  // The command says the agent has to be stopped.
  cli::options opts;
  std::string error;
  ASSERT_TRUE(cli::parse({"delete", "--alias", "logs_a"}, opts, error)) << error;
  std::ostringstream out, err;
  std::istringstream in;
  nsclient::core::storage_file_backend cli_store(path_, logger_);
  EXPECT_EQ(cli::exit_ok, cli::run(cli_store, opts, out, err, in));
  EXPECT_NE(std::string::npos, err.str().find("Stop the agent")) << err.str();
}

TEST_F(FileStoreAdminTest, a_file_that_could_not_be_read_to_the_end_is_not_written) {
  storage_test::write_store_file(dir_ / "nsclient.db", 2, {{"WEBServer", "c", "k1", "v"}, {"WEBServer", "c", "k2", "v"}});
  std::string whole;
  {
    std::ifstream in((dir_ / "nsclient.db").string().c_str(), std::ios::binary);
    whole.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  {
    std::ofstream((dir_ / "nsclient.db").string().c_str(), std::ios::binary | std::ios::trunc) << whole.substr(0, whole.size() - 3);
  }
  nsclient::core::storage_file_backend store(path_, logger_);
  record_list listed;
  const storage_admin_result read = store.admin_list(storage_selection(), false, listed);
  EXPECT_TRUE(read.ok());
  EXPECT_FALSE(read.message.empty());
  storage_change_report report;
  EXPECT_EQ(code::failed, store.admin_delete(pick("WEBServer"), false, report).code);
}

#ifdef NSCP_HAVE_SQLITE

// ===== the SQLite store ======================================================

class raw_db {
  sqlite3 *db_ = nullptr;

 public:
  explicit raw_db(const boost::filesystem::path &file) {
    EXPECT_EQ(SQLITE_OK, sqlite3_open_v2(file.string().c_str(), &db_, SQLITE_OPEN_READWRITE, nullptr)) << file.string();
    sqlite3_busy_timeout(db_, 5000);
  }
  ~raw_db() { sqlite3_close_v2(db_); }
  raw_db(const raw_db &) = delete;
  raw_db &operator=(const raw_db &) = delete;
  bool exec(const char *sql) { return sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
  std::string one(const char *sql) {
    sqlite3_stmt *stmt = nullptr;
    std::string ret = "<none>";
    EXPECT_EQ(SQLITE_OK, sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr)) << sql;
    if (stmt && sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *text = sqlite3_column_text(stmt, 0);
      ret = text ? std::string(reinterpret_cast<const char *>(text), sqlite3_column_bytes(stmt, 0)) : std::string("<null>");
    }
    sqlite3_finalize(stmt);
    return ret;
  }
};

class SqliteAdminTest : public ::testing::Test, protected storage_dir {
 protected:
  std::int64_t now_ = 1700000000;

  void SetUp() override { make_dir(); }
  void TearDown() override { remove_dir(); }

  std::unique_ptr<nsclient::core::storage_sqlite_backend> open() {
    std::unique_ptr<nsclient::core::storage_sqlite_backend> b(new nsclient::core::storage_sqlite_backend(path_, logger_));
    b->set_clock([this]() { return now_; });
    return b;
  }
  boost::filesystem::path db_file() const { return dir_ / "nsclient.sqlite3"; }
  void put(const storage_owner &o, const PB::Storage::Storage_Entry &e) {
    auto agent = open();
    ASSERT_TRUE(agent->put(o, e));
  }
  record_list list(const storage_selection &s = storage_selection(), bool expired = false) {
    auto cli = open();
    record_list records;
    const storage_admin_result r = cli->admin_list(s, expired, records);
    EXPECT_TRUE(r.ok()) << r.message;
    return records;
  }
};

TEST_F(SqliteAdminTest, listing_is_not_a_read) {
  put(storage_owner("WEBServer", ""), transient("web.sessions", "sessions", "s", 100));
  now_ += 90;
  const record_list records = list();
  ASSERT_EQ(1u, records.size());
  EXPECT_EQ(0, records.front().entry.last_read());
  EXPECT_EQ(1700000000 + 100, records.front().entry.expires());
  {
    raw_db db(db_file());
    EXPECT_EQ("<null>", db.one("SELECT last_read FROM entries"));
  }
  // A list just before it expires did not keep it alive.
  now_ += 20;
  EXPECT_TRUE(list().empty());
}

TEST_F(SqliteAdminTest, expired_entries_are_listed_only_when_asked_for_and_marked) {
  put(storage_owner("WEBServer", ""), transient("web.sessions", "old", "s", 10));
  put(storage_owner("WEBServer", ""), make_entry("web.sessions", "kept", "k"));
  now_ += 60;
  EXPECT_EQ((std::vector<std::string>{"WEBServer:|web.sessions|kept=k"}), flat(list()));
  const record_list all = list(storage_selection(), true);
  ASSERT_EQ(2u, all.size());
  EXPECT_FALSE(all[0].expired);
  EXPECT_EQ("old", all[1].entry.key());
  EXPECT_TRUE(all[1].expired);

  // A delete takes it along, and counts it apart.
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_delete(pick("WEBServer"), true, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_EQ(1u, report.expired);
}

TEST_F(SqliteAdminTest, prune_deletes_and_counts_expired_entries) {
  put(storage_owner("WEBServer", ""), transient("web.sessions", "a", "s", 10));
  put(storage_owner("WEBServer", ""), transient("web.sessions", "b", "s", 10));
  put(storage_owner("Other", ""), transient("c", "k", "v", 10));
  put(storage_owner("WEBServer", ""), make_entry("web.sessions", "kept", "k"));
  now_ += 60;
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_prune(true, report).ok());
  }
  EXPECT_EQ(3u, report.changed);
  {
    raw_db db(db_file());
    EXPECT_EQ("4", db.one("SELECT count(*) FROM entries"));
  }
  report = storage_change_report();
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_prune(false, report).ok());
  }
  EXPECT_EQ(3u, report.changed);
  EXPECT_EQ(1u, report.owners_removed);
  raw_db db(db_file());
  EXPECT_EQ("1", db.one("SELECT count(*) FROM entries"));
  EXPECT_EQ("WEBServer", db.one("SELECT group_concat(plugin) FROM owners"));
}

TEST_F(SqliteAdminTest, an_import_keeps_the_times_and_the_lifetime_it_is_given) {
  storage_record r{"WEBServer", "", transient("web.sessions", "s", "v", 1000000)};
  r.entry.set_created(1600000000);
  r.entry.set_last_written(1690000000);
  r.entry.set_last_read(1699999000);
  r.entry.set_private_data(true);
  storage_record p{"WEBServer", "", make_entry("web.sessions", "p", "persistent")};
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_import(record_list{r, p}, conflict_policy::keep_target, true, false, report).ok());
  }
  const record_list records = list();
  ASSERT_EQ(2u, records.size());
  const PB::Storage::Storage_Entry &persistent = records[0].entry;
  EXPECT_EQ(PB::Storage::Storage_Entry::PERSISTENT, persistent.lifetime());
  EXPECT_EQ(now_, persistent.created());
  EXPECT_EQ(now_, persistent.last_written());
  EXPECT_EQ(0, persistent.last_read());
  const PB::Storage::Storage_Entry &e = records[1].entry;
  EXPECT_EQ(PB::Storage::Storage_Entry::TRANSIENT, e.lifetime());
  EXPECT_EQ(1000000, e.ttl_seconds());
  EXPECT_EQ(1600000000, e.created());
  EXPECT_EQ(1690000000, e.last_written());
  EXPECT_EQ(1699999000, e.last_read());
  EXPECT_EQ(1699999000 + 1000000, e.expires());
  EXPECT_TRUE(e.private_data());
}

TEST_F(SqliteAdminTest, unresolved_and_legacy_owners_are_listed_renamed_and_deleted) {
  // An older agent's file: one owner per name, and (version 1) the legacy one.
  storage_test::write_store_file(dir_ / "nsclient.db", 2, {{"logs_a", "logfile.bookmarks", "/var/log/a", "100"}});
  {
    auto agent = open();
    agent->load();  // imports it
  }
  EXPECT_EQ((std::vector<std::string>{":logs_a|logfile.bookmarks|/var/log/a=100"}), flat(list(pick(""))));
  storage_move move;
  move.from = pick("", "logs_a");
  move.to_plugin = std::string("CheckLogFile");
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_move(move, false, report).ok());
  }
  EXPECT_EQ((std::vector<std::string>{"CheckLogFile:logs_a|logfile.bookmarks|/var/log/a=100"}), flat(list()));

  // The legacy owner: written by an agent before owners existed.
  boost::filesystem::remove(db_file());
  boost::filesystem::remove(dir_ / "nsclient.db.bak");
  storage_test::write_store_file(dir_ / "nsclient.db", 1, {{"CheckSystem", "web.sessions", "sessions", "old"}});
  {
    auto agent = open();
    agent->load();
  }
  EXPECT_EQ((std::vector<std::string>{":|web.sessions|sessions=old"}), flat(list(pick("", ""))));
  move = storage_move();
  move.from = pick("", "");
  move.to_plugin = std::string("WEBServer");
  move.to_alias = std::string("");
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_move(move, false, report).ok());
  }
  {
    auto agent = open();
    storage_backend::entry_list entries;
    ASSERT_TRUE(agent->try_get(storage_owner("WEBServer", ""), "web.sessions", std::string(), entries));
    EXPECT_EQ((std::map<std::string, std::string>{{"sessions", "old"}}), storage_test::as_map(entries));
  }
  report = storage_change_report();
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_delete(pick("WEBServer"), false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  raw_db db(db_file());
  EXPECT_EQ("0", db.one("SELECT count(*) FROM owners"));
}

TEST_F(SqliteAdminTest, a_read_only_verb_shows_an_old_file_without_importing_it) {
  storage_test::write_store_file(dir_ / "nsclient.db", 2, {{"WEBServer", "web.sessions", "sessions", "old"}});
  auto cli = open();
  record_list records;
  const storage_admin_result r = cli->admin_list(storage_selection(), false, records);
  ASSERT_TRUE(r.ok());
  EXPECT_FALSE(r.message.empty());
  EXPECT_EQ((std::vector<std::string>{":WEBServer|web.sessions|sessions=old"}), flat(records));
  cli->close();
  EXPECT_EQ((std::vector<std::string>{"nsclient.db"}), files());
}

TEST_F(SqliteAdminTest, a_write_verb_imports_an_old_file_first) {
  storage_test::write_store_file(dir_ / "nsclient.db", 2, {{"WEBServer", "web.sessions", "sessions", "old"}, {"WEBServer", "c", "k", "v"}});
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_delete(pick("", "WEBServer", "c"), false, report).ok());
  }
  EXPECT_EQ(1u, report.changed);
  EXPECT_TRUE(boost::filesystem::exists(dir_ / "nsclient.db.bak"));
  EXPECT_EQ((std::vector<std::string>{":WEBServer|web.sessions|sessions=old"}), flat(list()));
}

TEST_F(SqliteAdminTest, a_dry_run_imports_an_old_file_into_nothing_but_a_copy) {
  storage_test::write_store_file(dir_ / "nsclient.db", 2, {{"WEBServer", "web.sessions", "sessions", "old"}, {"WEBServer", "c", "k", "v"}});
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_delete(pick("", "WEBServer"), true, report).ok());
  }
  EXPECT_EQ(2u, report.changed);
  report = storage_change_report();
  {
    auto cli = open();
    record_list records{storage_record{"", "WEBServer", make_entry("c", "k", "new")}};
    ASSERT_TRUE(cli->admin_import(records, conflict_policy::keep_target, true, true, report).ok());
  }
  EXPECT_EQ(1u, report.kept);
  EXPECT_EQ((std::vector<std::string>{"nsclient.db"}), files());
}

TEST_F(SqliteAdminTest, a_database_this_build_cannot_use_is_reported_and_left_alone) {
  {
    std::ofstream(db_file().string().c_str(), std::ios::binary) << "this is not a database, not even close to one........";
  }
  auto cli = open();
  record_list records;
  const storage_admin_result r = cli->admin_list(storage_selection(), false, records);
  EXPECT_EQ(code::failed, r.code);
  storage_change_report report;
  EXPECT_EQ(code::failed, cli->admin_delete(pick("x"), false, report).code);
  cli->close();
  EXPECT_EQ((std::vector<std::string>{"nsclient.sqlite3"}), files());
}

TEST_F(SqliteAdminTest, a_database_held_by_another_process_is_busy_and_nothing_changes) {
  put(storage_owner("WEBServer", ""), make_entry("c", "k", "v"));
  raw_db holder(db_file());
  ASSERT_TRUE(holder.exec("BEGIN IMMEDIATE"));
  storage_change_report report;
  {
    auto cli = open();
    EXPECT_EQ(code::busy, cli->admin_delete(pick("WEBServer"), false, report).code);
    // A list takes no write lock: it still reads.
    record_list records;
    EXPECT_TRUE(cli->admin_list(storage_selection(), false, records).ok());
    EXPECT_EQ(1u, records.size());
  }
  ASSERT_TRUE(holder.exec("ROLLBACK"));
  EXPECT_EQ(1u, list().size());
}

TEST_F(SqliteAdminTest, a_refused_rename_or_import_changes_nothing) {
  put(storage_owner("A", ""), make_entry("c", "k1", "a1"));
  put(storage_owner("A", ""), make_entry("c", "k2", "a2"));
  put(storage_owner("B", ""), make_entry("c", "k2", "b2"));
  storage_move move;
  move.from = pick("A");
  move.to_plugin = std::string("B");
  storage_change_report report;
  {
    auto cli = open();
    EXPECT_EQ(code::refused, cli->admin_move(move, false, report).code);
  }
  EXPECT_EQ((std::vector<std::string>{"A:|c|k1=a1", "A:|c|k2=a2", "B:|c|k2=b2"}), flat(list()));
  record_list records{storage_record{"C", "", make_entry("c", "new", "x")}, storage_record{"B", "", make_entry("c", "k2", "x")}};
  {
    auto cli = open();
    EXPECT_EQ(code::refused, cli->admin_import(records, conflict_policy::refuse, true, false, report).code);
  }
  EXPECT_EQ((std::vector<std::string>{"A:|c|k1=a1", "A:|c|k2=a2", "B:|c|k2=b2"}), flat(list()));
  raw_db db(db_file());
  EXPECT_EQ("2", db.one("SELECT count(*) FROM owners"));
}

TEST_F(SqliteAdminTest, an_expired_target_entry_does_not_conflict) {
  put(storage_owner("A", ""), make_entry("c", "k", "a"));
  put(storage_owner("B", ""), transient("c", "k", "b", 10));
  now_ += 60;
  storage_move move;
  move.from = pick("A");
  move.to_plugin = std::string("B");
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_move(move, false, report).ok());
  }
  EXPECT_TRUE(report.conflicts.empty());
  EXPECT_EQ((std::vector<std::string>{"B:|c|k=a"}), flat(list(storage_selection(), true)));
}

TEST_F(SqliteAdminTest, the_sql_is_written_out_in_full) {
  // The rule the store's SQL follows (see the note at the top of
  // storage_sqlite_backend.cpp) holds for the statements added for the
  // command: every one is a literal, with every value a parameter. This
  // pins the one place a selection could have been put together at run
  // time: an owner named "'; DROP TABLE entries; --" is just a name.
  put(storage_owner("'; DROP TABLE entries; --", ""), make_entry("c", "k", "v"));
  EXPECT_EQ(1u, list(pick("'; DROP TABLE entries; --")).size());
  storage_change_report report;
  {
    auto cli = open();
    ASSERT_TRUE(cli->admin_delete(pick("x' OR '1'='1"), false, report).ok());
  }
  EXPECT_EQ(0u, report.changed);
  EXPECT_EQ(1u, list().size());
}

#endif

// ===== the export format =====================================================

TEST(StorageExportTest, every_field_and_every_byte_round_trips) {
  record_list records;
  storage_record text{"WEBServer", "", make_entry("web.sessions", "sessions", "plain text \xc3\xa5\xc3\xa4\xc3\xb6")};
  text.entry.set_private_data(true);
  text.entry.set_created(100);
  text.entry.set_last_written(200);
  text.entry.set_last_read(300);
  records.push_back(text);
  storage_record binary{"CheckLogFile", "logs_a", make_entry("bin", "k", std::string("a\0b\xff", 4))};
  binary.entry.set_binary_data(true);
  records.push_back(binary);
  // Not marked binary, but not UTF-8 either.
  records.push_back(storage_record{"", "old", make_entry("ctx", "latin1", "caf\xe9")});
  records.push_back(storage_record{"", "", make_entry("ctx", "empty", "")});
  // A NUL in text is text.
  records.push_back(storage_record{"X", "", make_entry("ctx", "nul", std::string("a\0b", 3))});
  storage_record t{"X", "y", transient("c", "t", "v", 3600)};
  t.entry.set_last_written(500);
  records.push_back(t);

  const std::string file = nsclient::core::storage_export::write(records, "sqlite", 12345);
  EXPECT_NE(std::string::npos, file.find("\"format\": \"nscp-storage-export\""));
  EXPECT_NE(std::string::npos, file.find("\"version\": 1"));
  EXPECT_NE(std::string::npos, file.find("\"value_encoding\":\"base64\""));
  record_list back;
  std::string error;
  ASSERT_TRUE(nsclient::core::storage_export::read(file, back, error)) << error;
  ASSERT_EQ(records.size(), back.size());
  for (std::size_t i = 0; i < records.size(); i++) {
    EXPECT_EQ(records[i].plugin, back[i].plugin) << i;
    EXPECT_EQ(records[i].alias, back[i].alias) << i;
    PB::Storage::Storage_Entry expected = records[i].entry;
    expected.set_expires(nsclient::core::storage_expires_at(expected));
    EXPECT_EQ(expected.SerializeAsString(), back[i].entry.SerializeAsString()) << i;
  }
  EXPECT_EQ(std::string("a\0b\xff", 4), back[1].entry.value());
  EXPECT_EQ("caf\xe9", back[2].entry.value());
  EXPECT_EQ(3600, back[5].entry.ttl_seconds());
  EXPECT_EQ(PB::Storage::Storage_Entry::TRANSIENT, back[5].entry.lifetime());
}

TEST(StorageExportTest, an_empty_export_is_a_valid_file) {
  record_list back;
  std::string error;
  EXPECT_TRUE(nsclient::core::storage_export::read(nsclient::core::storage_export::write(record_list(), "file", 1), back, error)) << error;
  EXPECT_TRUE(back.empty());
}

TEST(StorageExportTest, what_is_not_an_export_of_this_version_is_refused) {
  record_list back;
  std::string error;
  EXPECT_FALSE(nsclient::core::storage_export::read("not json", back, error));
  EXPECT_FALSE(nsclient::core::storage_export::read("{\"format\":\"something\",\"version\":1,\"entries\":[]}", back, error));
  EXPECT_FALSE(nsclient::core::storage_export::read("{\"format\":\"nscp-storage-export\",\"version\":2,\"entries\":[]}", back, error));
  EXPECT_NE(std::string::npos, error.find("newer")) << error;
  EXPECT_FALSE(
      nsclient::core::storage_export::read("{\"format\":\"nscp-storage-export\",\"version\":1,\"entries\":[{\"plugin\":\"a\",\"context\":\"c\",\"key\":\"k\","
                                           "\"value\":\"!!\",\"value_encoding\":\"base64\"}]}",
                                           back, error));
  EXPECT_FALSE(nsclient::core::storage_export::read(
      "{\"format\":\"nscp-storage-export\",\"version\":1,\"entries\":[{\"plugin\":\"a\",\"context\":\"c\",\"value\":\"v\"}]}", back, error));
  EXPECT_NE(std::string::npos, error.find("\"key\"")) << error;
  EXPECT_FALSE(nsclient::core::storage_export::read(
      "{\"format\":\"nscp-storage-export\",\"version\":1,\"entries\":[{\"plugin\":\"a\",\"context\":\"c\",\"key\":\"k\",\"value\":\"v\",\"created\":-1}]}",
      back, error));
  EXPECT_TRUE(back.empty());
  // Members it does not know are ignored.
  EXPECT_TRUE(
      nsclient::core::storage_export::read("{\"format\":\"nscp-storage-export\",\"version\":1,\"extra\":1,\"entries\":[{\"plugin\":\"a\",\"context\":\"c\","
                                           "\"key\":\"k\",\"value\":\"v\",\"new\":true}]}",
                                           back, error))
      << error;
  ASSERT_EQ(1u, back.size());
  EXPECT_EQ("", back.front().alias);
}

// ===== the command line ======================================================

TEST(StorageCliTest, arguments_that_do_not_go_together_are_refused) {
  cli::options opts;
  std::string error;
  EXPECT_FALSE(cli::parse({}, opts, error));
  EXPECT_FALSE(cli::parse({"frobnicate"}, opts, error));
  EXPECT_FALSE(cli::parse({"delete", "--values"}, opts, error));
  EXPECT_NE(std::string::npos, error.find("--values does not apply to delete")) << error;
  EXPECT_FALSE(cli::parse({"list", "--show-private"}, opts, error));
  EXPECT_FALSE(cli::parse({"list", "--nonsense"}, opts, error));
  EXPECT_FALSE(cli::parse({"list", "stray"}, opts, error));
  EXPECT_FALSE(cli::parse({"rename", "--plugin", "A"}, opts, error));
  EXPECT_FALSE(cli::parse({"rename", "--to-alias", "x"}, opts, error));
  EXPECT_FALSE(cli::parse({"rename", "--plugin", "A", "--to-context", "x"}, opts, error));
  EXPECT_FALSE(cli::parse({"rename", "--plugin", "A", "--context", "c", "--to-key", "x"}, opts, error));
  EXPECT_FALSE(cli::parse({"rename", "--plugin", "A", "--to-alias", "x", "--merge", "--overwrite"}, opts, error));
  EXPECT_FALSE(cli::parse({"rename", "--plugin", "A", "--to-plugin", ""}, opts, error));
  EXPECT_FALSE(cli::parse({"list", "--unresolved", "--plugin", "A"}, opts, error));
  EXPECT_FALSE(cli::parse({"list", "--legacy", "--alias", "A"}, opts, error));
  EXPECT_FALSE(cli::parse({"prune", "--plugin", "A"}, opts, error));
  EXPECT_FALSE(cli::parse({"list", "--create"}, opts, error));
  EXPECT_FALSE(cli::parse({"list", "--database", ""}, opts, error));
}

TEST(StorageCliTest, owners_known_by_name_only_have_options_of_their_own) {
  cli::options opts;
  std::string error;
  ASSERT_TRUE(cli::parse({"list", "--unresolved", "--alias", "logs_a"}, opts, error)) << error;
  EXPECT_EQ(std::string(), opts.selection.plugin.value());
  EXPECT_EQ("logs_a", opts.selection.alias.value());
  cli::options legacy;
  ASSERT_TRUE(cli::parse({"delete", "--legacy"}, legacy, error)) << error;
  EXPECT_EQ(std::string(), legacy.selection.plugin.value());
  EXPECT_EQ(std::string(), legacy.selection.alias.value());
  cli::options empty_plugin;
  ASSERT_TRUE(cli::parse({"list", "--plugin", ""}, empty_plugin, error)) << error;
  EXPECT_EQ(std::string(), empty_plugin.selection.plugin.value());
}

class StorageCliRunTest : public ::testing::Test, protected storage_dir {
 protected:
  void SetUp() override { make_dir(); }
  void TearDown() override { remove_dir(); }

  std::unique_ptr<storage_admin> store(const boost::optional<std::string> &database = boost::none) { return cli::make_store(path_, logger_, database); }
  boost::filesystem::path store_file() { return store()->location(); }
  int run(const std::vector<std::string> &args, std::string &out, std::string &err, const std::string &input = std::string()) {
    cli::options opts;
    std::string error;
    EXPECT_TRUE(cli::parse(args, opts, error)) << error;
    std::ostringstream o, e;
    std::istringstream in(input);
    auto s = store(opts.database);
    const int rc = cli::run(*s, opts, o, e, in);
    out = o.str();
    err = e.str();
    return rc;
  }
  void seed() {
    record_list records{storage_record{"WEBServer", "", make_entry("web.sessions", "sessions", "secret-session")},
                        storage_record{"CheckLogFile", "logs_a", make_entry("logfile.bookmarks", "/var/log/a", "100")}};
    records[0].entry.set_private_data(true);
    storage_change_report report;
    auto s = store();
    ASSERT_TRUE(s->admin_import(records, conflict_policy::keep_target, true, false, report).ok());
  }
};

TEST_F(StorageCliRunTest, deleting_everything_needs_all) {
  seed();
  std::string out, err;
  EXPECT_EQ(cli::exit_refused, run({"delete"}, out, err));
  EXPECT_NE(std::string::npos, err.find("--all")) << err;
  EXPECT_EQ(cli::exit_ok, run({"delete", "--all", "--dry-run"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("Would delete 2 entries")) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--json"}, out, err));
  EXPECT_NE(std::string::npos, out.find("\"entries\":1")) << out;
}

TEST_F(StorageCliRunTest, a_listing_withholds_private_values_unless_asked_twice) {
  seed();
  std::string out, err;
  EXPECT_EQ(cli::exit_ok, run({"list", "--entries"}, out, err)) << err;
  EXPECT_EQ(std::string::npos, out.find("secret-session")) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--entries", "--values"}, out, err)) << err;
  EXPECT_EQ(std::string::npos, out.find("secret-session")) << out;
  EXPECT_NE(std::string::npos, out.find("100")) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--entries", "--values", "--json"}, out, err)) << err;
  EXPECT_EQ(std::string::npos, out.find("secret-session")) << out;
  EXPECT_NE(std::string::npos, out.find("\"value_withheld\":true")) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--entries", "--values", "--show-private"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("secret-session")) << out;
}

TEST_F(StorageCliRunTest, a_listing_goes_as_far_as_the_selection) {
  seed();
  std::string out, err;
  EXPECT_EQ(cli::exit_ok, run({"list"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("CONTEXTS")) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--alias", "logs_a"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("logfile.bookmarks")) << out;
  EXPECT_EQ(std::string::npos, out.find("/var/log/a")) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--alias", "logs_a", "--context", "logfile.bookmarks"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("/var/log/a")) << out;
}

TEST_F(StorageCliRunTest, every_verb_fails_when_there_is_no_store_and_names_the_file) {
  const std::vector<std::vector<std::string>> commands = {
      {"list"},
      {"list", "--json"},
      {"export"},
      {"import"},
      {"import", "--dry-run"},
      {"delete", "--all"},
      {"delete", "--all", "--dry-run"},
      {"rename", "--plugin", "A", "--to-plugin", "B"},
      {"prune"},
      {"prune", "--json"},
  };
  const std::string nothing = nsclient::core::storage_export::write(record_list(), "test", 0);
  for (const std::vector<std::string> &command : commands) {
    std::string out, err;
    EXPECT_EQ(cli::exit_not_found, run(command, out, err, nothing)) << command.front();
    EXPECT_EQ("", out) << command.front();
    EXPECT_NE(std::string::npos, err.find(store()->location())) << err;
    EXPECT_NE(std::string::npos, err.find("the agent has not stored anything yet, or it is elsewhere")) << err;
    EXPECT_TRUE(files().empty()) << command.front();
  }
}

TEST_F(StorageCliRunTest, an_import_starts_a_store_only_when_told_to) {
  const std::string data =
      nsclient::core::storage_export::write(record_list{storage_record{"WEBServer", "", make_entry("c", "k", "v")}}, "test", 0);
  std::string out, err;
  EXPECT_EQ(cli::exit_not_found, run({"import"}, out, err, data));
  EXPECT_NE(std::string::npos, err.find("--create")) << err;
  EXPECT_EQ(cli::exit_ok, run({"import", "--create", "--dry-run"}, out, err, data)) << err;
  EXPECT_NE(std::string::npos, out.find("Would import 1 entry")) << out;
  EXPECT_TRUE(files().empty());
  EXPECT_EQ(cli::exit_ok, run({"import", "--create"}, out, err, data)) << err;
  EXPECT_TRUE(boost::filesystem::exists(store_file()));
#ifndef WIN32
  struct stat st = {};
  ASSERT_EQ(0, ::stat(store()->location().c_str(), &st));
  EXPECT_EQ(0600u, static_cast<unsigned>(st.st_mode & 0777));
#endif
  // Once it is there, neither needs nor minds it.
  EXPECT_EQ(cli::exit_ok, run({"import"}, out, err, data)) << err;
  EXPECT_EQ(cli::exit_ok, run({"import", "--create"}, out, err, data)) << err;
}

TEST_F(StorageCliRunTest, the_answer_says_which_file_it_is_about) {
  seed();
  std::string out, err;
  const std::string header = "# Store: " + store()->location() + "\n";
  EXPECT_EQ(cli::exit_ok, run({"list"}, out, err)) << err;
  EXPECT_EQ(0u, out.find(header)) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--entries"}, out, err)) << err;
  EXPECT_EQ(0u, out.find(header)) << out;
  EXPECT_EQ(cli::exit_ok, run({"list", "--plugin", "NoSuch"}, out, err)) << err;
  EXPECT_EQ(header + "Nothing is stored under that selection.\n", out);
  EXPECT_EQ(cli::exit_ok, run({"prune", "--json"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("\"database\":")) << out;
}

TEST_F(StorageCliRunTest, another_database_can_be_named) {
  seed();
  const boost::filesystem::path copy = dir_ / "copy" / "other.sqlite3";
  std::string out, err;
  EXPECT_EQ(cli::exit_not_found, run({"list", "--database", copy.string()}, out, err));
  EXPECT_NE(std::string::npos, err.find(copy.string())) << err;
  EXPECT_FALSE(boost::filesystem::exists(copy.parent_path()));

  std::string data;
  ASSERT_EQ(cli::exit_ok, run({"export", "--alias", "logs_a"}, data, err)) << err;
  EXPECT_EQ(cli::exit_not_found, run({"import", "--database", copy.string()}, out, err, data));
  EXPECT_EQ(cli::exit_ok, run({"import", "--database", copy.string(), "--create"}, out, err, data)) << err;
  EXPECT_EQ(cli::exit_ok, run({"delete", "--all", "--dry-run", "--database", copy.string()}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("Would delete 1 entry")) << out;
  // The agent's own has what it had, by its name too.
  EXPECT_EQ(cli::exit_ok, run({"delete", "--all", "--dry-run", "--database", store()->location()}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("Would delete 2 entries")) << out;
}

#ifdef NSCP_HAVE_SQLITE
TEST_F(StorageCliRunTest, an_old_file_is_not_imported_into_a_database_that_was_named) {
  storage_test::write_store_file(dir_ / "nsclient.db", 2, {{"WEBServer", "c", "k", "old"}});
  const boost::filesystem::path other = dir_ / "other.sqlite3";
  std::string out, err;
  EXPECT_EQ(cli::exit_not_found, run({"list", "--database", other.string()}, out, err));
  const std::string nothing = nsclient::core::storage_export::write(record_list(), "test", 0);
  EXPECT_EQ(cli::exit_ok, run({"import", "--create", "--database", other.string()}, out, err, nothing)) << err;
  EXPECT_EQ(cli::exit_ok, run({"list", "--database", other.string()}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("Nothing is stored under that selection")) << out;
  EXPECT_TRUE(boost::filesystem::exists(dir_ / "nsclient.db"));
  // The agent's own list does show it, and says the database is still to come.
  EXPECT_EQ(cli::exit_ok, run({"list"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("(not created yet)")) << out;
  EXPECT_NE(std::string::npos, err.find("nsclient.db")) << err;
}

TEST_F(StorageCliRunTest, an_empty_file_is_no_store_and_is_left_alone) {
  { std::ofstream create((dir_ / "nsclient.sqlite3").string().c_str()); }
  std::string out, err;
  EXPECT_EQ(cli::exit_not_found, run({"list"}, out, err)) << err;
  EXPECT_EQ(cli::exit_not_found, run({"delete", "--all"}, out, err)) << err;
  EXPECT_EQ(0u, boost::filesystem::file_size(dir_ / "nsclient.sqlite3"));
  EXPECT_EQ((std::vector<std::string>{"nsclient.sqlite3"}), files());
}

// A copy somebody made (`sqlite3 ... .backup`) uses another journal mode, and
// may be somewhere only for looking at.
TEST_F(StorageCliRunTest, listing_a_copy_does_not_change_it) {
  seed();
  const boost::filesystem::path copy = dir_ / "copy.sqlite3";
  {
    raw_db db(dir_ / "nsclient.sqlite3");
    ASSERT_TRUE(db.exec("PRAGMA journal_mode=DELETE"));
  }
  boost::filesystem::copy_file(dir_ / "nsclient.sqlite3", copy);
#ifndef WIN32
  ASSERT_EQ(0, ::chmod(copy.string().c_str(), 0640));
#endif
  std::string out, err;
  EXPECT_EQ(cli::exit_ok, run({"list", "--database", copy.string()}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("WEBServer")) << out;
  raw_db db(copy);
  EXPECT_EQ("delete", db.one("PRAGMA journal_mode"));
#ifndef WIN32
  struct stat st = {};
  ASSERT_EQ(0, ::stat(copy.string().c_str(), &st));
  EXPECT_EQ(0640u, static_cast<unsigned>(st.st_mode & 0777));
#endif
}
#endif

TEST_F(StorageCliRunTest, an_export_file_is_the_owners_alone_and_not_overwritten_by_accident) {
  seed();
  const std::string file = (dir_ / "backup.json").string();
  std::string out, err;
  EXPECT_EQ(cli::exit_ok, run({"export", "--file", file}, out, err)) << err;
  EXPECT_TRUE(out.empty());
  EXPECT_NE(std::string::npos, err.find("private")) << err;
#ifndef WIN32
  struct stat st = {};
  ASSERT_EQ(0, ::stat(file.c_str(), &st));
  EXPECT_EQ(0600u, static_cast<unsigned>(st.st_mode & 0777));
#endif
  EXPECT_EQ(cli::exit_refused, run({"export", "--file", file}, out, err));
  EXPECT_EQ(cli::exit_ok, run({"export", "--file", file, "--force"}, out, err)) << err;
  std::string contents;
  {
    std::ifstream in(file.c_str(), std::ios::binary);
    contents.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  // A backup: the private value is in it.
  EXPECT_NE(std::string::npos, contents.find("secret-session"));
  EXPECT_EQ(cli::exit_ok, run({"import", "--file", file}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("2 entries were already stored and kept")) << out;
}

TEST_F(StorageCliRunTest, an_import_can_put_one_owners_entries_under_another) {
  seed();
  std::string exported, err, out;
  ASSERT_EQ(cli::exit_ok, run({"export", "--alias", "logs_a"}, exported, err)) << err;
  EXPECT_EQ(cli::exit_ok, run({"import", "--to-alias", "logs_c"}, out, err, exported)) << err;
  EXPECT_EQ(cli::exit_ok, run({"list", "--alias", "logs_c", "--context", "logfile.bookmarks", "--json"}, out, err)) << err;
  EXPECT_NE(std::string::npos, out.find("/var/log/a")) << out;
  // Several owners cannot all go under one.
  std::string both;
  ASSERT_EQ(cli::exit_ok, run({"export"}, both, err)) << err;
  EXPECT_EQ(cli::exit_refused, run({"import", "--to-alias", "x"}, out, err, both));
  EXPECT_EQ(cli::exit_failed, run({"import"}, out, err, "garbage"));
}

}  // namespace
