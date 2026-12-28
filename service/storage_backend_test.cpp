// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The store's behaviour, run against every backend this build has: the file
// store always, and the SQLite store when the build has SQLite. Then what is
// the SQLite store's alone - write-through, the import of an older agent's
// nsclient.db, transactions, and what it does with a database it cannot use.
//
// storage_test.cpp holds the file store's own tests (its file format, save()
// and the flush), which run against it in every build.

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <nscapi/protobuf/storage.hpp>
#include <string>
#include <thread>
#include <vector>

#include "path_manager.hpp"
#include "plugins/plugin_manager.hpp"
#include "storage_file_backend.hpp"
#include "storage_files.hpp"
#include "storage_manager.hpp"
#include "storage_query_handler.hpp"
#include "storage_test_helpers.hpp"
#ifdef WIN32
#include <list>
#include <win/acl.hpp>
#endif
#ifdef NSCP_HAVE_SQLITE
#include <sqlite3.h>
#ifndef WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "storage_sqlite_backend.hpp"
#endif

namespace {

using nsclient::core::storage_manager;
using storage_test::as_map;
using storage_test::make_entry;
using storage_test::recording_logger;
using storage_test::storage_test_plugin;
typedef std::map<std::string, std::string> kv;

// Ids as the real plugin list hands them out.
constexpr int kSystem = 0;  // CheckSystem
constexpr int kWeb = 1;     // WEBServer
constexpr int kLogA = 2;    // CheckLogFile, alias "logs_a"
constexpr int kLogB = 3;    // CheckLogFile, alias "logs_b"

class storage_fixture {
 protected:
  boost::filesystem::path dir_;
  std::shared_ptr<recording_logger> logger_;
  nsclient::core::path_instance path_;
  nsclient::core::plugin_mgr_instance plugins_;
  std::shared_ptr<storage_manager> store_;

  void set_up() {
    dir_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-storage-backend-%%%%-%%%%-%%%%");
    boost::filesystem::create_directories(dir_);
    logger_ = std::make_shared<recording_logger>();
    path_ = std::make_shared<nsclient::core::path_manager>(logger_);
    path_->set_overrides({{"data-path", dir_.string()}, {"storage-path", dir_.string()}});
    plugins_ = std::make_shared<nsclient::core::plugin_manager>(path_, logger_);
    plugins_->get_plugin_list()->append_plugin(std::make_shared<storage_test_plugin>(kSystem, "CheckSystem"));
    plugins_->get_plugin_list()->append_plugin(std::make_shared<storage_test_plugin>(kWeb, "WEBServer"));
    plugins_->get_plugin_list()->append_plugin(std::make_shared<storage_test_plugin>(kLogA, "CheckLogFile", "logs_a"));
    plugins_->get_plugin_list()->append_plugin(std::make_shared<storage_test_plugin>(kLogB, "CheckLogFile", "logs_b"));
  }
  void tear_down() {
    store_.reset();
    plugins_.reset();
    boost::system::error_code ec;
    boost::filesystem::remove_all(dir_, ec);
  }

  boost::filesystem::path legacy_file() const { return dir_ / "nsclient.db"; }

  PB::Storage::StorageResponseMessage run(const PB::Storage::StorageRequestMessage &request) {
    PB::Storage::StorageResponseMessage response;
    nsclient::core::storage_query_handler(store_, plugins_, logger_, request).parse(response);
    return response;
  }
  static void add_put(PB::Storage::StorageRequestMessage &request, int plugin_id, const std::string &context, const std::string &key,
                      const std::string &value, bool flush = false) {
    auto *payload = request.add_payload();
    payload->set_plugin_id(plugin_id);
    payload->mutable_put()->mutable_entry()->CopyFrom(make_entry(context, key, value));
    payload->mutable_put()->set_flush(flush);
  }
  static void add_get(PB::Storage::StorageRequestMessage &request, int plugin_id, const std::string &context, bool own_only = false) {
    auto *payload = request.add_payload();
    payload->set_plugin_id(plugin_id);
    payload->mutable_get()->set_context(context);
    payload->mutable_get()->set_own_only(own_only);
  }
  PB::Storage::StorageResponseMessage put(int plugin_id, const std::string &context, const std::string &key, const std::string &value, bool flush = false) {
    PB::Storage::StorageRequestMessage request;
    add_put(request, plugin_id, context, key, value, flush);
    return run(request);
  }
  // A put of a whole entry (lifetime, TTL and whatever else it carries).
  PB::Storage::StorageResponseMessage put_entry(int plugin_id, const PB::Storage::Storage::Entry &entry, bool flush = false) {
    PB::Storage::StorageRequestMessage request;
    auto *payload = request.add_payload();
    payload->set_plugin_id(plugin_id);
    payload->mutable_put()->mutable_entry()->CopyFrom(entry);
    payload->mutable_put()->set_flush(flush);
    return run(request);
  }
  // The entries a get answers with, metadata and all.
  std::vector<PB::Storage::Storage::Entry> get_entries(int plugin_id, const std::string &context, bool own_only = false) {
    PB::Storage::StorageRequestMessage request;
    add_get(request, plugin_id, context, own_only);
    const PB::Storage::StorageResponseMessage response = run(request);
    std::vector<PB::Storage::Storage::Entry> ret;
    EXPECT_EQ(1, response.payload_size());
    for (const auto &p : response.payload()) {
      EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, p.result().code()) << p.result().message();
      for (const auto &e : p.get().entry()) ret.push_back(e);
    }
    return ret;
  }
  static PB::Storage::Storage::Entry transient_entry(const std::string &context, const std::string &key, const std::string &value,
                                                     std::int64_t ttl_seconds = 0) {
    PB::Storage::Storage::Entry e = make_entry(context, key, value);
    e.set_lifetime(PB::Storage::Storage::Entry::TRANSIENT);
    e.set_ttl_seconds(ttl_seconds);
    return e;
  }
  kv get(int plugin_id, const std::string &context, bool own_only = false) {
    PB::Storage::StorageRequestMessage request;
    add_get(request, plugin_id, context, own_only);
    const PB::Storage::StorageResponseMessage response = run(request);
    kv ret;
    EXPECT_EQ(1, response.payload_size());
    for (const auto &p : response.payload()) {
      EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, p.result().code()) << p.result().message();
      for (const auto &e : p.get().entry()) ret[e.key()] = e.value();
    }
    return ret;
  }
};

// ===== every backend ========================================================

class StorageBackendTest : public ::testing::TestWithParam<std::string>, protected storage_fixture {
 protected:
  void SetUp() override {
    set_up();
    store_ = make_store();
  }
  void TearDown() override { tear_down(); }

  std::shared_ptr<storage_manager> make_store() {
    std::unique_ptr<nsclient::core::storage_backend> backend;
#ifdef NSCP_HAVE_SQLITE
    if (GetParam() == "sqlite") backend.reset(new nsclient::core::storage_sqlite_backend(path_, logger_));
#endif
    if (!backend) backend.reset(new nsclient::core::storage_file_backend(path_, logger_));
    return std::make_shared<storage_manager>(logger_, std::move(backend));
  }

  // What a restart does: the file store is saved at shutdown and read at
  // boot; the SQLite store only needs closing (and not even that).
  void restart() {
    if (GetParam() == "file") store_->save();
    store_->close();
    store_ = make_store();
    store_->load();
  }
};

std::vector<std::string> backends() {
  std::vector<std::string> ret{"file"};
#ifdef NSCP_HAVE_SQLITE
  ret.push_back("sqlite");
#endif
  return ret;
}

TEST_P(StorageBackendTest, put_then_get_returns_the_entry) {
  EXPECT_TRUE(store_->put("plugin", make_entry("ctx", "key", "value")));
  const auto entries = store_->get("plugin", "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("ctx", entries.front().context());
  EXPECT_EQ("key", entries.front().key());
  EXPECT_EQ("value", entries.front().value());
  EXPECT_TRUE(logger_->errors.empty());
}

TEST_P(StorageBackendTest, a_get_of_nothing_stored_succeeds_with_nothing) {
  storage_manager::entry_list entries;
  EXPECT_TRUE(store_->try_get("plugin", "ctx", entries));
  EXPECT_TRUE(entries.empty());
}

TEST_P(StorageBackendTest, put_with_the_same_key_replaces_the_value) {
  store_->put("plugin", make_entry("ctx", "key", "first"));
  store_->put("plugin", make_entry("ctx", "key", "second"));
  EXPECT_EQ((kv{{"key", "second"}}), as_map(store_->get("plugin", "ctx")));
}

TEST_P(StorageBackendTest, entries_come_back_in_key_order) {
  store_->put("plugin", make_entry("ctx", "c", "3"));
  store_->put("plugin", make_entry("ctx", "a", "1"));
  store_->put("plugin", make_entry("ctx", "b", "2"));
  std::vector<std::string> keys;
  for (const auto &e : store_->get("plugin", "ctx")) keys.push_back(e.key());
  EXPECT_EQ((std::vector<std::string>{"a", "b", "c"}), keys);
}

TEST_P(StorageBackendTest, get_is_scoped_to_the_owner_and_the_context) {
  store_->put("plugin", make_entry("ctx", "mine", "1"));
  store_->put("plugin", make_entry("other", "elsewhere", "2"));
  store_->put("another", make_entry("ctx", "theirs", "3"));
  EXPECT_EQ((kv{{"mine", "1"}}), as_map(store_->get("plugin", "ctx")));
  EXPECT_TRUE(store_->get("nobody", "ctx").empty());
}

TEST_P(StorageBackendTest, a_separator_in_a_context_or_a_key_does_not_merge_two_entries) {
  EXPECT_TRUE(store_->put("plugin", make_entry("app", "db.host", "first")));
  EXPECT_TRUE(store_->put("plugin", make_entry("app.db", "host", "second")));
  EXPECT_TRUE(store_->put("a.b", make_entry("c", "key", "third")));
  EXPECT_TRUE(store_->put("a", make_entry("b.c", "key", "fourth")));
  restart();
  EXPECT_EQ((kv{{"db.host", "first"}}), as_map(store_->get("plugin", "app")));
  EXPECT_EQ((kv{{"host", "second"}}), as_map(store_->get("plugin", "app.db")));
  EXPECT_EQ((kv{{"key", "third"}}), as_map(store_->get("a.b", "c")));
  EXPECT_EQ((kv{{"key", "fourth"}}), as_map(store_->get("a", "b.c")));
}

TEST_P(StorageBackendTest, every_field_survives_a_restart_byte_for_byte) {
  // A NUL in a value marked binary, and in the context and the key, which
  // are strings all the same. (Bytes that are not UTF-8 cannot reach the
  // store through a request, whose fields are protobuf strings; the file
  // store cannot write them either. The SQLite store keeps them, below.)
  const std::string binary("bin\0ary\x01", 8);
  auto entry = make_entry(std::string("c\0tx", 4), std::string("k\0ey", 4), binary);
  entry.set_binary_data(true);
  entry.set_private_data(true);
  EXPECT_TRUE(store_->put("plugin", entry));
  EXPECT_TRUE(store_->put("plugin", make_entry(std::string("c\0tx", 4), "plain", "value")));
  restart();

  const auto entries = store_->get("plugin", std::string("c\0tx", 4));
  ASSERT_EQ(2u, entries.size());
  const auto &first = entries.front();
  EXPECT_EQ(std::string("k\0ey", 4), first.key());
  EXPECT_EQ(std::string("c\0tx", 4), first.context());
  EXPECT_EQ(binary, first.value());
  EXPECT_TRUE(first.binary_data());
  EXPECT_TRUE(first.private_data());
  EXPECT_EQ("plain", entries.back().key());
  EXPECT_FALSE(entries.back().binary_data());
  EXPECT_FALSE(entries.back().private_data());
  // A NUL ends nothing: "c" is another context.
  EXPECT_TRUE(store_->get("plugin", "c").empty());
}

// Modules "delete" by storing an empty value (the API has no delete). The
// entry is kept, empty, and a get hands it back: the modules skip it.
TEST_P(StorageBackendTest, an_empty_value_is_stored_and_read_back_as_an_entry) {
  store_->put("plugin", make_entry("ctx", "gone", "something"));
  store_->put("plugin", make_entry("ctx", "gone", ""));
  restart();
  const auto entries = store_->get("plugin", "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("gone", entries.front().key());
  EXPECT_EQ("", entries.front().value());
}

TEST_P(StorageBackendTest, modules_and_their_instances_are_kept_apart_through_the_handler) {
  put(kWeb, "web.sessions", "sessions", "web-state");
  put(kSystem, "web.sessions", "sessions", "something-else");
  put(kLogA, "logfile.bookmarks", "/var/log/a", "100");
  put(kLogB, "logfile.bookmarks", "/var/log/b", "200");
  restart();
  EXPECT_EQ((kv{{"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_EQ((kv{{"sessions", "something-else"}}), get(kSystem, "web.sessions"));
  EXPECT_EQ((kv{{"/var/log/a", "100"}}), get(kLogA, "logfile.bookmarks"));
  EXPECT_EQ((kv{{"/var/log/b", "200"}}), get(kLogB, "logfile.bookmarks"));
}

TEST_P(StorageBackendTest, requests_in_one_message_run_in_order) {
  PB::Storage::StorageRequestMessage request;
  add_get(request, kWeb, "ctx");
  add_put(request, kWeb, "ctx", "key", "value");
  add_get(request, kWeb, "ctx");
  const auto response = run(request);
  ASSERT_EQ(3, response.payload_size());
  EXPECT_EQ(0, response.payload(0).get().entry_size());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, response.payload(1).result().code());
  ASSERT_EQ(1, response.payload(2).get().entry_size());
  EXPECT_EQ("value", response.payload(2).get().entry(0).value());
}

TEST_P(StorageBackendTest, a_flushed_put_is_answered_ok) {
  const auto response = put(kWeb, "web.sessions", "sessions", "web-state", true);
  ASSERT_EQ(1, response.payload_size());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, response.payload(0).result().code()) << response.payload(0).result().message();
  EXPECT_TRUE(logger_->errors.empty());
}

// ----- the pre-version-2 file: entries held until a module claims them -------

TEST_P(StorageBackendTest, a_legacy_file_is_claimed_context_by_context_by_the_first_module_to_read_it) {
  storage_test::write_store_file(legacy_file(), 1,
                                 {
                                     {"CheckSystem", "web.sessions", "sessions", "old-web-state"},
                                     {"CheckSystem", "disk.trends", "C:", "trend"},
                                     {"", "logfile.bookmarks", "/var/log/a", "100"},
                                 });
  restart();

  EXPECT_EQ((kv{{"sessions", "old-web-state"}}), get(kWeb, "web.sessions"));
  // Moved, not copied.
  EXPECT_TRUE(get(kSystem, "web.sessions").empty());
  EXPECT_EQ((kv{{"sessions", "old-web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_EQ((kv{{"/var/log/a", "100"}}), get(kLogA, "logfile.bookmarks"));
  EXPECT_TRUE(get(kLogB, "logfile.bookmarks").empty());

  // The claims hold across a restart, and what nobody claimed is still
  // waiting for its module.
  restart();
  EXPECT_TRUE(get(kSystem, "web.sessions").empty());
  EXPECT_EQ((kv{{"sessions", "old-web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_EQ((kv{{"/var/log/a", "100"}}), get(kLogA, "logfile.bookmarks"));
  EXPECT_EQ((kv{{"C:", "trend"}}), get(kSystem, "disk.trends"));
}

TEST_P(StorageBackendTest, an_own_only_read_does_not_claim_legacy_entries) {
  storage_test::write_store_file(legacy_file(), 1, {{"CheckSystem", "web.sessions", "sessions", "old-web-state"}});
  restart();
  EXPECT_TRUE(get(kSystem, "web.sessions", true).empty());
  EXPECT_EQ((kv{{"sessions", "old-web-state"}}), get(kWeb, "web.sessions"));
}

TEST_P(StorageBackendTest, a_module_with_state_of_its_own_does_not_take_legacy_entries) {
  storage_test::write_store_file(legacy_file(), 1, {{"CheckSystem", "web.sessions", "sessions", "old-web-state"}});
  restart();
  put(kWeb, "web.sessions", "sessions", "new-web-state");
  EXPECT_EQ((kv{{"sessions", "new-web-state"}}), get(kWeb, "web.sessions"));
  // ... and the legacy entry is still there for someone without state.
  EXPECT_EQ((kv{{"sessions", "old-web-state"}}), get(kSystem, "web.sessions"));
}

TEST_P(StorageBackendTest, claiming_a_context_does_not_take_a_longer_context_it_is_a_prefix_of) {
  storage_test::write_store_file(legacy_file(), 1,
                                 {
                                     {"CheckSystem", "disk", "a", "1"},
                                     {"CheckSystem", "disk.trends", "C:", "trend"},
                                 });
  restart();
  EXPECT_EQ((kv{{"a", "1"}}), get(kWeb, "disk"));
  EXPECT_EQ((kv{{"C:", "trend"}}), get(kSystem, "disk.trends"));
}

// A version 2 file is taken at its word: its owners are the modules (by
// alias when they had one), and nothing is claimed.
TEST_P(StorageBackendTest, a_version_2_file_is_found_by_its_owners) {
  storage_test::write_store_file(legacy_file(), 2,
                                 {
                                     {"WEBServer", "web.sessions", "sessions", "web-state"},
                                     {"logs_a", "logfile.bookmarks", "/var/log/a", "100"},
                                     {"logs_b", "logfile.bookmarks", "/var/log/b", "200"},
                                 });
  restart();
  EXPECT_EQ((kv{{"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_TRUE(get(kSystem, "web.sessions").empty());
  EXPECT_EQ((kv{{"/var/log/a", "100"}}), get(kLogA, "logfile.bookmarks"));
  EXPECT_EQ((kv{{"/var/log/b", "200"}}), get(kLogB, "logfile.bookmarks"));
  // Written over after the restart, it is the module's own entry that changes.
  put(kWeb, "web.sessions", "sessions", "newer");
  restart();
  EXPECT_EQ((kv{{"sessions", "newer"}}), get(kWeb, "web.sessions"));
}

// Plugins store from their own threads, and a request holds the store for its
// whole transaction: requests from several threads at once all get through,
// none is lost, and none waits out the lock.
TEST_P(StorageBackendTest, requests_from_several_threads_at_once_are_all_stored) {
  const int threads = 4;
  const int rounds = 50;
  std::vector<std::thread> workers;
  std::vector<int> failures(threads, 0);
  for (int t = 0; t < threads; t++) {
    workers.emplace_back([this, t, rounds, &failures]() {
      const int plugin = t % 2 == 0 ? kWeb : kLogA;
      for (int i = 0; i < rounds; i++) {
        PB::Storage::StorageRequestMessage request;
        add_put(request, plugin, "t" + std::to_string(t), "k" + std::to_string(i), std::to_string(i));
        add_get(request, plugin, "t" + std::to_string(t));
        add_put(request, plugin, "t" + std::to_string(t), "last", std::to_string(i));
        const PB::Storage::StorageResponseMessage response = run(request);
        for (const auto &p : response.payload()) {
          if (p.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) failures[t]++;
        }
      }
    });
  }
  for (std::thread &w : workers) w.join();
  for (int t = 0; t < threads; t++) {
    EXPECT_EQ(0, failures[t]) << t;
    const kv stored = get(t % 2 == 0 ? kWeb : kLogA, "t" + std::to_string(t));
    EXPECT_EQ(static_cast<std::size_t>(rounds + 1), stored.size()) << t;
    EXPECT_EQ(std::to_string(rounds - 1), stored.count("last") ? stored.at("last") : std::string()) << t;
  }
  EXPECT_TRUE(logger_->errors.empty());
}

// ----- lifetime and metadata -------------------------------------------------

// Every store takes a transient put: the SQLite store honours it, the file
// store keeps the entry for good (see storage_backend). Either way it is
// stored, and read back like any other.
TEST_P(StorageBackendTest, a_transient_put_is_stored_and_read_back) {
  const auto response = put_entry(kWeb, transient_entry("web.sessions", "sessions", "web-state", 3600));
  ASSERT_EQ(1, response.payload_size());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, response.payload(0).result().code()) << response.payload(0).result().message();
  put_entry(kWeb, transient_entry("web.sessions", "default-ttl", "x"));
  EXPECT_EQ((kv{{"default-ttl", "x"}, {"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  restart();
  EXPECT_EQ((kv{{"default-ttl", "x"}, {"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_TRUE(logger_->errors.empty());
}

// The times are the store's to say: what a put claims about them is ignored.
TEST_P(StorageBackendTest, metadata_sent_with_a_put_is_ignored) {
  auto entry = make_entry("ctx", "key", "value");
  entry.set_created(5);
  entry.set_last_written(6);
  entry.set_last_read(7);
  entry.set_expires(8);
  ASSERT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put_entry(kWeb, entry).payload(0).result().code());
  const auto entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("value", entries.front().value());
  EXPECT_NE(5, entries.front().created());
  EXPECT_NE(6, entries.front().last_written());
  EXPECT_NE(7, entries.front().last_read());
  EXPECT_EQ(0, entries.front().expires());
  EXPECT_EQ(PB::Storage::Storage::Entry::PERSISTENT, entries.front().lifetime());
}

// Both backends answer a get for one key with that key alone.
TEST_P(StorageBackendTest, a_get_for_one_key_answers_with_that_entry_only) {
  put(kWeb, "ctx", "a", "1");
  put(kWeb, "ctx", "b", "2");
  PB::Storage::StorageRequestMessage request;
  auto *payload = request.add_payload();
  payload->set_plugin_id(kWeb);
  payload->mutable_get()->set_context("ctx");
  payload->mutable_get()->set_key("b");
  const auto response = run(request);
  ASSERT_EQ(1, response.payload_size());
  ASSERT_EQ(1, response.payload(0).get().entry_size());
  EXPECT_EQ("b", response.payload(0).get().entry(0).key());
  EXPECT_EQ("2", response.payload(0).get().entry(0).value());
  EXPECT_EQ((kv{{"a", "1"}, {"b", "2"}}), get(kWeb, "ctx"));
}

INSTANTIATE_TEST_SUITE_P(Backends, StorageBackendTest, ::testing::ValuesIn(backends()),
                         [](const ::testing::TestParamInfo<std::string> &info) { return info.param; });

// ===== the file store: lifetime and metadata ================================

class FileStoreLifetimeTest : public ::testing::Test, protected storage_fixture {
 protected:
  void SetUp() override {
    set_up();
    store_ = storage_test::make_file_store(path_, logger_);
  }
  void TearDown() override { tear_down(); }

  // The blocks of nsclient.db, as written.
  std::vector<PB::Storage::Storage::Block> read_blocks() {
    std::vector<PB::Storage::Storage::Block> ret;
    std::ifstream in(legacy_file().string().c_str(), std::ios::in | std::ios::binary);
    ::google::protobuf::io::IstreamInputStream raw(&in);
    ::google::protobuf::io::CodedInputStream coded(&raw);
    PB::Storage::Storage::File header;
    EXPECT_TRUE(storage_test::read_chunk(coded, header));
    for (long long i = 0; i < header.entries(); i++) {
      PB::Storage::Storage::Block block;
      EXPECT_TRUE(storage_test::read_chunk(coded, block));
      ret.push_back(block);
    }
    return ret;
  }
};

// The file store keeps everything for good and records no times, so a get
// says exactly that - and nothing of it reaches the file, which stays what an
// older agent writes and reads.
TEST_F(FileStoreLifetimeTest, lifetime_and_metadata_are_neither_honoured_nor_written) {
  auto entry = transient_entry("web.sessions", "sessions", "web-state", 60);
  entry.set_created(5);
  entry.set_last_written(6);
  entry.set_last_read(7);
  entry.set_expires(8);
  ASSERT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put_entry(kWeb, entry).payload(0).result().code());

  const auto entries = get_entries(kWeb, "web.sessions");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("web-state", entries.front().value());
  EXPECT_EQ(PB::Storage::Storage::Entry::PERSISTENT, entries.front().lifetime());
  EXPECT_EQ(0, entries.front().ttl_seconds());
  EXPECT_EQ(0, entries.front().created());
  EXPECT_EQ(0, entries.front().last_written());
  EXPECT_EQ(0, entries.front().last_read());
  EXPECT_EQ(0, entries.front().expires());

  ASSERT_TRUE(store_->save());
  const auto blocks = read_blocks();
  ASSERT_EQ(1u, blocks.size());
  // Byte for byte the entry an older agent writes.
  EXPECT_EQ(make_entry("web.sessions", "sessions", "web-state").SerializeAsString(), blocks.front().entry().SerializeAsString());
}

// A file a newer agent wrote with those fields in it reads the same way.
TEST_F(FileStoreLifetimeTest, metadata_found_in_the_file_is_dropped) {
  {
    std::ofstream out(legacy_file().string().c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
    ::google::protobuf::io::OstreamOutputStream raw(&out);
    ::google::protobuf::io::CodedOutputStream coded(&raw);
    PB::Storage::Storage::File header;
    header.set_version(nsclient::core::storage_file_backend::file_version);
    header.set_entries(1);
    storage_test::write_chunk(coded, header);
    PB::Storage::Storage::Block block;
    block.set_owner("WEBServer");
    block.mutable_entry()->CopyFrom(transient_entry("web.sessions", "sessions", "web-state", 60));
    block.mutable_entry()->set_created(5);
    block.mutable_entry()->set_expires(65);
    storage_test::write_chunk(coded, block);
  }
  store_->load();
  const auto entries = get_entries(kWeb, "web.sessions");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("web-state", entries.front().value());
  EXPECT_EQ(PB::Storage::Storage::Entry::PERSISTENT, entries.front().lifetime());
  EXPECT_EQ(0, entries.front().created());
  EXPECT_EQ(0, entries.front().expires());
}

#ifdef NSCP_HAVE_SQLITE

// ===== the SQLite store =====================================================

// A connection of its own to a database file: what another process (a CLI)
// sees, and how a test reaches behind the store.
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

  void exec(const std::string &sql) {
    char *message = nullptr;
    EXPECT_EQ(SQLITE_OK, sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &message)) << sql << ": " << (message ? message : "");
    sqlite3_free(message);
  }
  // The first column of every row, as text.
  std::vector<std::string> column(const std::string &sql) {
    std::vector<std::string> ret;
    sqlite3_stmt *stmt = nullptr;
    EXPECT_EQ(SQLITE_OK, sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr)) << sql << ": " << sqlite3_errmsg(db_);
    while (stmt && sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *text = sqlite3_column_text(stmt, 0);
      ret.emplace_back(text ? std::string(reinterpret_cast<const char *>(text), sqlite3_column_bytes(stmt, 0)) : std::string("<null>"));
    }
    sqlite3_finalize(stmt);
    return ret;
  }
  std::string one(const std::string &sql) {
    const std::vector<std::string> rows = column(sql);
    return rows.empty() ? std::string("<none>") : rows.front();
  }
};

std::string read_file(const boost::filesystem::path &file) {
  std::ifstream in(file.string().c_str(), std::ios::in | std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

class SqliteStorageTest : public ::testing::Test, protected storage_fixture {
 protected:
  nsclient::core::storage_sqlite_backend *backend_ = nullptr;
  // The store's clock: every store the fixture makes reads the time here, so
  // a test moves it rather than waiting.
  std::int64_t now_ = static_cast<std::int64_t>(std::time(nullptr));

  void SetUp() override {
    set_up();
    store_ = make_store();
  }
  void TearDown() override { tear_down(); }

  std::shared_ptr<storage_manager> make_store() {
    backend_ = new nsclient::core::storage_sqlite_backend(path_, logger_);
    backend_->set_clock([this]() { return now_; });
    return std::make_shared<storage_manager>(logger_, std::unique_ptr<nsclient::core::storage_backend>(backend_));
  }
  void reopen() {
    store_->close();
    store_ = make_store();
    store_->load();
  }
  boost::filesystem::path db_file() const { return dir_ / "nsclient.sqlite3"; }
  // The files in the data directory whose name starts with `prefix`.
  std::vector<boost::filesystem::path> files_starting(const std::string &prefix) const {
    std::vector<boost::filesystem::path> ret;
    for (boost::filesystem::directory_iterator it(dir_), end; it != end; ++it) {
      const std::string name = it->path().filename().string();
      const bool journal = name.size() > 4 && (name.compare(name.size() - 4, 4, "-wal") == 0 || name.compare(name.size() - 4, 4, "-shm") == 0);
      if (name.compare(0, prefix.size(), prefix) == 0 && !journal) ret.push_back(it->path());
    }
    return ret;
  }
};

TEST_F(SqliteStorageTest, the_database_is_nsclient_sqlite3_in_the_storage_path) {
  // Compared as paths: on Windows the expanded data path joins with a `/`.
  EXPECT_EQ(db_file(), boost::filesystem::path(backend_->get_filename()));
  store_->load();
  put(kWeb, "ctx", "key", "value");
  EXPECT_TRUE(boost::filesystem::exists(db_file()));
  EXPECT_FALSE(boost::filesystem::exists(legacy_file()));
  raw_db db(db_file());
  EXPECT_EQ("wal", db.one("PRAGMA journal_mode"));
  EXPECT_EQ("1", db.one("SELECT value FROM meta WHERE key = 'schema_version'"));
}

TEST_F(SqliteStorageTest, a_put_is_on_disk_without_a_save) {
  ASSERT_TRUE(put(kWeb, "web.sessions", "sessions", "web-state").payload(0).result().code() == PB::Common::Result_StatusCodeType_STATUS_OK);
  // Another connection, while this one is still open and nothing was saved.
  raw_db db(db_file());
  EXPECT_EQ("web-state", db.one("SELECT CAST(value AS TEXT) FROM entries WHERE context = 'web.sessions' AND key = 'sessions'"));
  EXPECT_EQ("WEBServer|", db.one("SELECT plugin || '|' || alias FROM owners"));
  EXPECT_EQ("0|<null>|<null>", db.one("SELECT lifetime || '|' || coalesce(ttl_seconds, '<null>') || '|' || coalesce(last_read, '<null>') FROM entries"));
  EXPECT_EQ("1", db.one("SELECT created > 0 AND last_written >= created FROM entries"));
  // ...and a second store, as a second agent process would open it.
  auto other = make_store();
  EXPECT_EQ((kv{{"sessions", "web-state"}}), as_map(other->get(nsclient::core::storage_owner("WEBServer", ""), "web.sessions")));
}

TEST_F(SqliteStorageTest, a_value_that_is_not_utf8_comes_back_byte_for_byte) {
  const std::string value("\xff\xfe\0\x80 not text", 13);
  auto entry = make_entry("ctx", "key", value);
  entry.set_binary_data(true);
  EXPECT_TRUE(store_->put("plugin", entry));
  reopen();
  const auto entries = store_->get("plugin", "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(value, entries.front().value());
  EXPECT_TRUE(entries.front().binary_data());
  raw_db db(db_file());
  EXPECT_EQ("blob", db.one("SELECT typeof(value) FROM entries"));
}

TEST_F(SqliteStorageTest, an_alias_is_stored_apart_from_the_module_name) {
  put(kLogA, "logfile.bookmarks", "/var/log/a", "100");
  put(kSystem, "x", "k", "v");
  raw_db db(db_file());
  EXPECT_EQ((std::vector<std::string>{"CheckLogFile|logs_a", "CheckSystem|"}), db.column("SELECT plugin || '|' || alias FROM owners ORDER BY plugin"));
}

TEST_F(SqliteStorageTest, a_write_through_another_connection_is_seen_at_once) {
  put(kWeb, "ctx", "key", "mine");
  // As a CLI would change it, underneath the running agent.
  {
    auto other = make_store();
    EXPECT_TRUE(other->put(nsclient::core::storage_owner("WEBServer", ""), make_entry("ctx", "key", "changed")));
    EXPECT_TRUE(other->put(nsclient::core::storage_owner("WEBServer", ""), make_entry("ctx", "added", "new")));
  }
  EXPECT_EQ((kv{{"added", "new"}, {"key", "changed"}}), get(kWeb, "ctx"));
  {
    raw_db db(db_file());
    db.exec("DELETE FROM entries WHERE key = 'added'");
  }
  EXPECT_EQ((kv{{"key", "changed"}}), get(kWeb, "ctx"));
}

TEST_F(SqliteStorageTest, a_flush_checkpoints_the_entry_into_the_database_file) {
  store_->load();
  const auto response = put(kWeb, "web.sessions", "sessions", "flushed-session-state", true);
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, response.payload(0).result().code());
  // In the main file, not only in the -wal beside it.
  EXPECT_NE(std::string::npos, read_file(db_file()).find("flushed-session-state"));
}

// ----- one request, one transaction ------------------------------------------

TEST_F(SqliteStorageTest, a_request_with_a_put_that_fails_stores_none_of_its_puts) {
  put(kWeb, "ctx", "before", "kept");
  // A put the database refuses, made to happen from outside the store.
  {
    raw_db db(db_file());
    db.exec("CREATE TRIGGER refuse_boom BEFORE INSERT ON entries WHEN NEW.key = 'boom' BEGIN SELECT RAISE(ABORT, 'refused by the test'); END");
  }
  PB::Storage::StorageRequestMessage request;
  add_put(request, kWeb, "ctx", "first", "1");
  add_get(request, kWeb, "ctx");
  add_put(request, kWeb, "ctx", "boom", "2");
  add_put(request, kWeb, "ctx", "after", "3");
  const auto response = run(request);

  ASSERT_EQ(4, response.payload_size());
  for (const int index : {0, 2, 3}) {
    EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_ERROR, response.payload(index).result().code()) << index;
    EXPECT_FALSE(response.payload(index).put().error().empty()) << index;
  }
  // The get answered what it saw, inside the request.
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, response.payload(1).result().code());
  EXPECT_EQ(2, response.payload(1).get().entry_size());
  // Nothing of the request is left, and what was there before is.
  EXPECT_EQ((kv{{"before", "kept"}}), get(kWeb, "ctx"));
  {
    raw_db db(db_file());
    db.exec("DROP TRIGGER refuse_boom");
  }
  // The store goes on working.
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put(kWeb, "ctx", "boom", "fine now").payload(0).result().code());
  EXPECT_EQ((kv{{"before", "kept"}, {"boom", "fine now"}}), get(kWeb, "ctx"));
}

TEST_F(SqliteStorageTest, an_unknown_plugin_in_a_request_fails_every_put_in_it) {
  PB::Storage::StorageRequestMessage request;
  add_put(request, kWeb, "ctx", "first", "1");
  add_put(request, 42, "ctx", "stolen", "2");
  const auto response = run(request);
  ASSERT_EQ(2, response.payload_size());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_ERROR, response.payload(0).result().code());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_ERROR, response.payload(1).result().code());
  EXPECT_TRUE(get(kWeb, "ctx").empty());
}

// ----- importing nsclient.db -------------------------------------------------

TEST_F(SqliteStorageTest, a_version_2_file_is_imported_once_and_kept_as_bak) {
  {
    // Written by the file store itself, as an older agent left it.
    auto file_store = storage_test::make_file_store(path_, logger_);
    auto binary = make_entry("bin", "k", std::string("a\0b", 3));
    binary.set_binary_data(true);
    file_store->put("WEBServer", make_entry("web.sessions", "sessions", "web-state"));
    file_store->put("logs_a", make_entry("logfile.bookmarks", "/var/log/a", "100"));
    file_store->put("CheckSystem", binary);
    ASSERT_TRUE(file_store->save());
  }
  store_->load();

  EXPECT_FALSE(boost::filesystem::exists(legacy_file()));
  EXPECT_TRUE(boost::filesystem::exists(dir_ / "nsclient.db.bak"));
  bool logged = false;
  for (const std::string &line : logger_->infos) logged = logged || line.find("imported 3 entries") != std::string::npos;
  EXPECT_TRUE(logged);
  {
    raw_db db(db_file());
    EXPECT_EQ(legacy_file(), boost::filesystem::path(db.one("SELECT value FROM meta WHERE key = 'imported_from'")));
    // Only the one name the file had: which module is not known yet.
    EXPECT_EQ((std::vector<std::string>{"|CheckSystem", "|WEBServer", "|logs_a"}), db.column("SELECT plugin || '|' || alias FROM owners ORDER BY alias"));
    // ...and everything imported is persistent.
    EXPECT_EQ("3|0", db.one("SELECT count(*) || '|' || (sum(lifetime) + count(ttl_seconds)) FROM entries"));
  }

  EXPECT_EQ((kv{{"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_EQ((kv{{"/var/log/a", "100"}}), get(kLogA, "logfile.bookmarks"));
  EXPECT_TRUE(get(kLogB, "logfile.bookmarks").empty());
  const auto binary = store_->get(nsclient::core::storage_owner("CheckSystem", ""), "bin");
  ASSERT_EQ(1u, binary.size());
  EXPECT_EQ(std::string("a\0b", 3), binary.front().value());
  EXPECT_TRUE(binary.front().binary_data());
  {
    // Found, so now known: the module that used the name took the row over.
    raw_db db(db_file());
    EXPECT_EQ((std::vector<std::string>{"CheckLogFile|logs_a", "CheckSystem|", "WEBServer|"}),
              db.column("SELECT plugin || '|' || alias FROM owners ORDER BY plugin"));
  }

  // A file that turns up again (an older agent run in between) is not read:
  // the database has moved on from it.
  storage_test::write_store_file(legacy_file(), 2, {{"WEBServer", "web.sessions", "sessions", "stale"}});
  reopen();
  EXPECT_EQ((kv{{"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_TRUE(boost::filesystem::exists(legacy_file()));
}

// A database that has state of its own when an old file turns up for the
// first time (the agent ran once before the file was put back): what the file
// held joins the module's entries, and the module's own win where both have
// the same key.
TEST_F(SqliteStorageTest, an_import_joins_a_module_that_already_has_entries) {
  put(kWeb, "web.sessions", "sessions", "written since");
  put(kWeb, "other", "mine", "1");
  store_->close();
  storage_test::write_store_file(legacy_file(), 2,
                                 {
                                     {"WEBServer", "web.sessions", "sessions", "from the file"},
                                     {"WEBServer", "web.sessions", "older", "from the file"},
                                 });
  store_ = make_store();
  store_->load();
  EXPECT_EQ((kv{{"older", "from the file"}, {"sessions", "written since"}}), get(kWeb, "web.sessions"));
  EXPECT_EQ((kv{{"mine", "1"}}), get(kWeb, "other"));
  raw_db db(db_file());
  EXPECT_EQ((std::vector<std::string>{"WEBServer|"}), db.column("SELECT plugin || '|' || alias FROM owners"));
}

TEST_F(SqliteStorageTest, a_legacy_file_is_imported_under_the_legacy_owner) {
  storage_test::write_store_file(legacy_file(), 1, {{"CheckSystem", "web.sessions", "sessions", "old-web-state"}});
  store_->load();
  {
    raw_db db(db_file());
    EXPECT_EQ("|", db.one("SELECT plugin || '|' || alias FROM owners"));
  }
  EXPECT_TRUE(get(kSystem, "web.sessions", true).empty());
  EXPECT_EQ((kv{{"sessions", "old-web-state"}}), get(kWeb, "web.sessions"));
  {
    raw_db db(db_file());
    EXPECT_EQ("WEBServer|", db.one("SELECT plugin || '|' || alias FROM owners JOIN entries ON owner_id = id"));
  }
}

TEST_F(SqliteStorageTest, a_file_that_could_not_be_renamed_is_not_imported_twice) {
  storage_test::write_store_file(legacy_file(), 2, {{"WEBServer", "web.sessions", "sessions", "web-state"}});
  // A directory with something in it where the .bak would go: the rename fails.
  boost::filesystem::create_directories(dir_ / "nsclient.db.bak" / "in-the-way");
  store_->load();
  EXPECT_TRUE(boost::filesystem::exists(legacy_file()));
  EXPECT_FALSE(logger_->errors.empty());
  EXPECT_EQ((kv{{"sessions", "web-state"}}), get(kWeb, "web.sessions"));

  put(kWeb, "web.sessions", "sessions", "changed since");
  reopen();
  EXPECT_EQ((kv{{"sessions", "changed since"}}), get(kWeb, "web.sessions"));
}

TEST_F(SqliteStorageTest, nothing_to_import_records_no_import) {
  store_->load();
  put(kWeb, "ctx", "key", "value");
  raw_db db(db_file());
  EXPECT_EQ("<none>", db.one("SELECT value FROM meta WHERE key = 'imported_from'"));
}

// ----- a database it cannot use ----------------------------------------------

TEST_F(SqliteStorageTest, a_file_that_is_not_a_database_is_moved_aside_and_a_fresh_one_started) {
  const std::string garbage(8192, 'x');
  { std::ofstream(db_file().string().c_str(), std::ios::binary) << garbage; }
  store_->load();
  EXPECT_FALSE(logger_->errors.empty());
  const auto moved = files_starting("nsclient.sqlite3.corrupt-");
  ASSERT_EQ(1u, moved.size());
  EXPECT_EQ(garbage, read_file(moved.front()));
  EXPECT_FALSE(backend_->is_in_memory());

  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put(kWeb, "ctx", "key", "value").payload(0).result().code());
  reopen();
  EXPECT_EQ((kv{{"key", "value"}}), get(kWeb, "ctx"));
}

TEST_F(SqliteStorageTest, a_database_that_is_not_ours_is_moved_aside_untouched) {
  {
    sqlite3 *db = nullptr;
    ASSERT_EQ(SQLITE_OK, sqlite3_open(db_file().string().c_str(), &db));
    sqlite3_exec(db, "CREATE TABLE something_else (x); INSERT INTO something_else VALUES (42)", nullptr, nullptr, nullptr);
    sqlite3_close(db);
  }
  store_->load();
  const auto moved = files_starting("nsclient.sqlite3.corrupt-");
  ASSERT_EQ(1u, moved.size());
  raw_db db(moved.front());
  EXPECT_EQ("42", db.one("SELECT x FROM something_else"));
  EXPECT_EQ("<none>", db.one("SELECT name FROM sqlite_master WHERE name = 'entries'"));
}

TEST_F(SqliteStorageTest, a_database_from_a_newer_agent_is_moved_aside_without_losing_anything) {
  put(kWeb, "ctx", "key", "written by a newer agent");
  store_->close();
  {
    raw_db db(db_file());
    db.exec("UPDATE meta SET value = '99' WHERE key = 'schema_version'");
  }
  store_ = make_store();
  store_->load();
  bool logged = false;
  for (const std::string &line : logger_->errors) logged = logged || line.find("newer") != std::string::npos;
  EXPECT_TRUE(logged);
  // A fresh store here...
  EXPECT_TRUE(get(kWeb, "ctx").empty());
  // ...and the newer one kept whole beside it.
  const auto moved = files_starting("nsclient.sqlite3.newer-");
  ASSERT_EQ(1u, moved.size());
  raw_db db(moved.front());
  EXPECT_EQ("99", db.one("SELECT value FROM meta WHERE key = 'schema_version'"));
  EXPECT_EQ("written by a newer agent", db.one("SELECT CAST(value AS TEXT) FROM entries"));
}

TEST_F(SqliteStorageTest, without_a_usable_location_the_store_lives_in_memory) {
  // The data path is under a regular file: no directory, no database there.
  const auto blocker = dir_ / "blocker";
  { std::ofstream(blocker.string()) << "x"; }
  path_->set_overrides({{"data-path", (blocker / "sub").string()}, {"storage-path", (blocker / "sub").string()}});
  store_ = make_store();
  store_->load();
  // Nothing is opened until something is stored, so nothing has failed yet.
  EXPECT_TRUE(logger_->errors.empty());

  // It works for this run...
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put(kWeb, "ctx", "key", "value").payload(0).result().code());
  EXPECT_TRUE(backend_->is_in_memory());
  EXPECT_FALSE(logger_->errors.empty());
  EXPECT_EQ((kv{{"key", "value"}}), get(kWeb, "ctx"));
  // ...but nothing reaches a disk, and a flush that asks for that says so.
  EXPECT_FALSE(store_->save());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_ERROR, put(kWeb, "ctx", "key", "value", true).payload(0).result().code());
}

// ${storage-path} and ${data-path} are two folders on Windows: the database is
// in the first, what an older agent left in the second.
TEST_F(SqliteStorageTest, an_old_file_is_imported_from_the_data_path_into_the_storage_path) {
  const boost::filesystem::path profile = dir_ / "profile";
  const boost::filesystem::path shared = dir_ / "shared" / "storage";
  boost::filesystem::create_directories(profile);
  path_->set_overrides({{"data-path", profile.string()}, {"storage-path", shared.string()}});
  store_ = make_store();
  storage_test::write_store_file(profile / "nsclient.db", 2, {{"WEBServer", "ctx", "key", "old"}});
  store_->load();
  EXPECT_EQ((kv{{"key", "old"}}), get(kWeb, "ctx"));
  EXPECT_TRUE(boost::filesystem::exists(shared / "nsclient.sqlite3"));
  EXPECT_FALSE(boost::filesystem::exists(profile / "nsclient.sqlite3"));
  EXPECT_FALSE(boost::filesystem::exists(profile / "nsclient.db"));
  EXPECT_TRUE(boost::filesystem::exists(profile / "nsclient.db.bak"));
}

// Where ${data-path} is a folder of the running account, only the service's is
// the agent's: a command somebody else runs must not import their own old file
// and record the import as done.
TEST_F(SqliteStorageTest, an_old_file_is_only_taken_by_the_service_or_when_the_data_path_is_set) {
  const boost::filesystem::path old = dir_ / "profile" / "nsclient.db";
  boost::filesystem::create_directories(old.parent_path());
  storage_test::write_store_file(old, 2, {{"WEBServer", "ctx", "key", "old"}});
  bool service = false;
  auto make = [&]() {
    std::unique_ptr<nsclient::core::storage_sqlite_backend> b(
        new nsclient::core::storage_sqlite_backend(path_, logger_, "${storage-path}/nsclient.sqlite3", old.string()));
    b->set_service_check([&service]() { return service; });
    return b;
  };
  const nsclient::core::storage_owner web("WEBServer", "");

  path_->set_overrides({{"storage-path", dir_.string()}});
  {
    auto someone = make();
    nsclient::core::record_list records;
    const nsclient::core::storage_admin_result r = someone->admin_list(nsclient::core::storage_selection(), false, records);
    EXPECT_EQ(nsclient::core::storage_admin_result::code_type::nothing_stored, r.code);
    EXPECT_NE(std::string::npos, r.message.find("start it once")) << r.message;
    ASSERT_TRUE(someone->put(web, make_entry("other", "k", "v")));
    nsclient::core::storage_manager::entry_list entries;
    ASSERT_TRUE(someone->try_get(web, "ctx", "", entries));
    EXPECT_TRUE(entries.empty());
  }
  EXPECT_TRUE(boost::filesystem::exists(old));

  service = true;
  {
    auto agent = make();
    agent->load();
    nsclient::core::storage_manager::entry_list entries;
    ASSERT_TRUE(agent->try_get(web, "ctx", "", entries));
    EXPECT_EQ(1u, entries.size());
  }
  EXPECT_FALSE(boost::filesystem::exists(old));

  // Set by the operator, it is the same folder for everybody.
  boost::filesystem::remove(db_file());
  boost::filesystem::rename(old.string() + ".bak", old);
  service = false;
  path_->set_overrides({{"storage-path", dir_.string()}, {"data-path", old.parent_path().string()}});
  {
    auto someone = make();
    someone->load();
    nsclient::core::storage_manager::entry_list entries;
    ASSERT_TRUE(someone->try_get(web, "ctx", "", entries));
    EXPECT_EQ(1u, entries.size());
  }
}

TEST_F(SqliteStorageTest, a_save_before_anything_was_stored_creates_nothing) {
  EXPECT_TRUE(store_->save());
  store_->close();
  EXPECT_FALSE(boost::filesystem::exists(db_file()));
}

// ----- what a review of the first version found ------------------------------

namespace {
// nsclient.db as an older agent left it, with three entries.
void write_old_store(const nsclient::core::path_instance &path, const nsclient::logging::logger_instance &logger) {
  auto file_store = storage_test::make_file_store(path, logger);
  file_store->put("WEBServer", make_entry("web.sessions", "sessions", "web-state"));
  file_store->put("logs_a", make_entry("logfile.bookmarks", "/var/log/a", "100"));
  file_store->put("CheckSystem", make_entry("ctx", "key", "value"));
  ASSERT_TRUE(file_store->save());
}
}  // namespace

TEST_F(SqliteStorageTest, an_old_file_that_was_not_read_to_the_end_is_not_recorded_as_imported) {
  write_old_store(path_, logger_);
  const std::string whole = read_file(legacy_file());
  // Cut short, as a read that failed half way would leave it.
  { std::ofstream(legacy_file().string().c_str(), std::ios::binary | std::ios::trunc) << whole.substr(0, whole.size() - 5); }

  store_->load();
  EXPECT_TRUE(boost::filesystem::exists(legacy_file()));
  EXPECT_FALSE(boost::filesystem::exists(dir_ / "nsclient.db.bak"));
  EXPECT_EQ(whole.substr(0, whole.size() - 5), read_file(legacy_file()));
  EXPECT_TRUE(get(kWeb, "web.sessions").empty());
  {
    raw_db db(db_file());
    EXPECT_EQ("<none>", db.one("SELECT value FROM meta WHERE key = 'imported_from'"));
    EXPECT_EQ("0", db.one("SELECT count(*) FROM entries"));
  }

  // Put right, it is imported by the next start - without undoing what was
  // stored in the meantime.
  put(kSystem, "ctx", "key", "newer");
  { std::ofstream(legacy_file().string().c_str(), std::ios::binary | std::ios::trunc) << whole; }
  reopen();
  EXPECT_FALSE(boost::filesystem::exists(legacy_file()));
  EXPECT_TRUE(boost::filesystem::exists(dir_ / "nsclient.db.bak"));
  EXPECT_EQ((kv{{"sessions", "web-state"}}), get(kWeb, "web.sessions"));
  EXPECT_EQ((kv{{"key", "newer"}}), get(kSystem, "ctx"));
}

TEST_F(SqliteStorageTest, the_file_store_says_how_reading_its_file_went) {
  typedef nsclient::core::storage_file_backend file_backend;
  EXPECT_EQ(file_backend::read_status::missing, file_backend(path_, logger_).read());

  write_old_store(path_, logger_);
  const std::string whole = read_file(legacy_file());
  EXPECT_EQ(file_backend::read_status::complete, file_backend(path_, logger_).read());

  { std::ofstream(legacy_file().string().c_str(), std::ios::binary | std::ios::trunc) << whole.substr(0, whole.size() - 5); }
  EXPECT_EQ(file_backend::read_status::incomplete, file_backend(path_, logger_).read());
  { std::ofstream(legacy_file().string().c_str(), std::ios::binary | std::ios::trunc) << whole.substr(0, 1); }
  EXPECT_EQ(file_backend::read_status::incomplete, file_backend(path_, logger_).read());
  // Nothing in it is nothing lost.
  { std::ofstream(legacy_file().string().c_str(), std::ios::binary | std::ios::trunc); }
  EXPECT_EQ(file_backend::read_status::complete, file_backend(path_, logger_).read());
  // There, but not a file that can be opened.
  boost::filesystem::remove(legacy_file());
  boost::filesystem::create_directory(legacy_file());
  EXPECT_EQ(file_backend::read_status::incomplete, file_backend(path_, logger_).read());
}

TEST_F(SqliteStorageTest, a_database_another_process_holds_is_not_moved_aside) {
  put(kWeb, "ctx", "key", "value");
  store_->close();
  {
    // Held for writing by another connection, past the busy timeout.
    raw_db other(db_file());
    other.exec("BEGIN EXCLUSIVE");
    store_ = make_store();
    nsclient::core::storage_manager::entry_list entries;
    EXPECT_FALSE(store_->try_get(nsclient::core::storage_owner("WEBServer", ""), "ctx", entries));
    other.exec("COMMIT");
  }
  EXPECT_TRUE(files_starting("nsclient.sqlite3.").empty());
  EXPECT_FALSE(backend_->is_in_memory());
  // ...and it is simply there again once the other process is done.
  EXPECT_EQ((kv{{"key", "value"}}), get(kWeb, "ctx"));
}

TEST_F(SqliteStorageTest, tables_that_are_not_ours_are_found_by_looking_at_them) {
  put(kWeb, "ctx", "key", "value");
  store_->close();
  {
    raw_db db(db_file());
    db.exec("ALTER TABLE entries RENAME COLUMN last_written TO something_else");
  }
  store_ = make_store();
  store_->load();
  EXPECT_EQ(1u, files_starting("nsclient.sqlite3.corrupt-").size());
  EXPECT_FALSE(backend_->is_in_memory());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put(kWeb, "ctx", "key", "value").payload(0).result().code());
}

#ifndef WIN32
// A root run (a package script, `sudo nscp ...`) that is first to open the
// store must not leave the unprivileged service a database it cannot write.
TEST_F(SqliteStorageTest, a_database_created_by_root_is_handed_to_the_owner_of_its_directory) {
  if (::geteuid() != 0) GTEST_SKIP() << "only root can give a file away";
  const uid_t service_uid = 65534;
  const gid_t service_gid = 65534;
  ASSERT_EQ(0, ::chown(dir_.string().c_str(), service_uid, service_gid));
  write_old_store(path_, logger_);

  store_->load();  // imports, so creates
  put(kWeb, "ctx", "key", "value");
  for (const char *suffix : {"", "-wal", "-shm"}) {
    struct stat st = {};
    ASSERT_EQ(0, ::stat((db_file().string() + suffix).c_str(), &st)) << suffix;
    EXPECT_EQ(service_uid, st.st_uid) << suffix;
    EXPECT_EQ(service_gid, st.st_gid) << suffix;
  }
  EXPECT_TRUE(logger_->errors.empty());
}

// The folder is made here as well, and a journal needs one it can write to.
TEST_F(SqliteStorageTest, a_storage_folder_created_by_root_is_handed_to_the_owner_of_the_data_path) {
  if (::geteuid() != 0) GTEST_SKIP() << "only root can give a folder away";
  const uid_t service_uid = 65534;
  ASSERT_EQ(0, ::chown(dir_.string().c_str(), service_uid, 65534));
  const boost::filesystem::path folder = dir_ / "a" / "b";
  path_->add_overrides({{"storage-path", folder.string()}});

  store_->load();
  put(kWeb, "ctx", "key", "value");
  for (const boost::filesystem::path &made : {dir_ / "a", folder, folder / "nsclient.sqlite3"}) {
    struct stat st = {};
    ASSERT_EQ(0, ::stat(made.string().c_str(), &st)) << made;
    EXPECT_EQ(service_uid, st.st_uid) << made;
  }
  EXPECT_TRUE(logger_->errors.empty());
  EXPECT_TRUE(logger_->warnings.empty());
}

// A folder that is there already is not taken from whoever it belongs to: the
// command says that the service cannot use it, and how to change that.
TEST_F(SqliteStorageTest, a_storage_folder_the_service_cannot_use_is_warned_about) {
  if (::geteuid() != 0) GTEST_SKIP() << "needs folders of two accounts, so root";
  ASSERT_EQ(0, ::chown(dir_.string().c_str(), 65534, 65534));
  const boost::filesystem::path folder = dir_ / "roots";
  boost::filesystem::create_directories(folder);
  path_->add_overrides({{"storage-path", folder.string()}});

  store_->load();
  put(kWeb, "ctx", "key", "value");
  struct stat st = {};
  ASSERT_EQ(0, ::stat(folder.string().c_str(), &st));
  EXPECT_EQ(0u, st.st_uid);
  ASSERT_EQ(1u, logger_->warnings.size());
  EXPECT_NE(std::string::npos, logger_->warnings.front().find("cannot use " + folder.string()));
  EXPECT_NE(std::string::npos, logger_->warnings.front().find("chown --reference="));
}
#endif

#ifndef WIN32
namespace {
unsigned mode_of(const boost::filesystem::path &file) {
  struct stat st = {};
  EXPECT_EQ(0, ::stat(file.string().c_str(), &st)) << file.string();
  return static_cast<unsigned>(st.st_mode & 07777);
}
}  // namespace

TEST_F(SqliteStorageTest, only_the_owner_can_read_the_database_and_its_journal) {
  const mode_t old_mask = ::umask(0);
  put(kWeb, "ctx", "key", "value");
  ::umask(old_mask);
  for (const char *suffix : {"", "-wal", "-shm"}) {
    EXPECT_EQ(0600u, mode_of(db_file().string() + suffix)) << suffix;
  }
}

TEST_F(SqliteStorageTest, a_database_others_can_read_is_made_private_when_it_is_opened) {
  put(kWeb, "ctx", "key", "value");
  store_->close();
  ASSERT_EQ(0, ::chmod(db_file().string().c_str(), 0644));
  // What a process that did not close it leaves.
  for (const char *suffix : {"-wal", "-shm"}) {
    const std::string file = db_file().string() + suffix;
    { std::ofstream create(file.c_str()); }
    ASSERT_EQ(0, ::chmod(file.c_str(), 0644));
  }
  store_ = make_store();
  store_->load();
  EXPECT_EQ((kv{{"key", "value"}}), get(kWeb, "ctx"));
  for (const char *suffix : {"", "-wal", "-shm"}) {
    EXPECT_EQ(0600u, mode_of(db_file().string() + suffix)) << suffix;
  }
}

// root:nsclient 2770: the service is let in by its group, so what root creates
// there has to be open to that group, and to nobody else.
TEST_F(SqliteStorageTest, a_folder_shared_through_its_group_keeps_the_group_in) {
  if (::geteuid() != 0) GTEST_SKIP() << "needs a group of its own, so root";
  const gid_t group = 65534;
  ASSERT_EQ(0, ::chown(dir_.string().c_str(), 0, group));
  ASSERT_EQ(0, ::chmod(dir_.string().c_str(), 02770));
  put(kWeb, "ctx", "key", "value");
  for (const char *suffix : {"", "-wal", "-shm"}) {
    struct stat st = {};
    ASSERT_EQ(0, ::stat((db_file().string() + suffix).c_str(), &st)) << suffix;
    EXPECT_EQ(group, st.st_gid) << suffix;
    EXPECT_EQ(0660u, static_cast<unsigned>(st.st_mode & 07777)) << suffix;
  }
  store_->close();

  // Opened again it stays so, less what others were given.
  ASSERT_EQ(0, ::chmod(db_file().string().c_str(), 0664));
  store_ = make_store();
  store_->load();
  EXPECT_EQ(0660u, mode_of(db_file()));
  store_->close();
  // A group that may only read the folder is not the service.
  ASSERT_EQ(0, ::chmod(dir_.string().c_str(), 0750));
  store_ = make_store();
  store_->load();
  EXPECT_EQ(0600u, mode_of(db_file()));
}

TEST_F(SqliteStorageTest, what_is_left_of_an_imported_file_is_private_too) {
  write_old_store(path_, logger_);
  // The file store keeps its file private itself.
  EXPECT_EQ(0600u, mode_of(legacy_file()));
  ASSERT_EQ(0, ::chmod(legacy_file().string().c_str(), 0644));
  store_->load();
  EXPECT_EQ(0600u, mode_of(dir_ / "nsclient.db.bak"));
}

TEST_F(SqliteStorageTest, a_link_in_place_of_a_journal_is_not_followed) {
  put(kWeb, "ctx", "key", "value");
  store_->close();
  const boost::filesystem::path other = dir_ / "somebody-elses";
  { std::ofstream(other.string().c_str()) << "x"; }
  ASSERT_EQ(0, ::chmod(other.string().c_str(), 0644));
  const std::string journal = db_file().string() + "-shm";
  boost::system::error_code ec;
  boost::filesystem::remove(journal, ec);
  boost::filesystem::create_symlink(other, journal);
  nsclient::core::storage_files::make_private(journal, [](const std::string &line) { ADD_FAILURE() << line; });
  EXPECT_EQ(0644u, mode_of(other));
  boost::filesystem::remove(journal);
}
#endif

// An agent that stores nothing leaves nothing behind: the file store only ever
// wrote a file when there was something to write, and installs that keep the
// working directory under watch rely on it.
TEST_F(SqliteStorageTest, starting_and_reading_create_no_database) {
  store_->load();
  EXPECT_TRUE(get(kWeb, "ctx").empty());
  EXPECT_TRUE(get(kSystem, "ctx", true).empty());
  EXPECT_TRUE(store_->claim_legacy(nsclient::core::storage_owner("WEBServer", ""), "ctx").empty());
  EXPECT_FALSE(backend_->is_in_memory());
  EXPECT_TRUE(store_->save());
  store_->close();
  EXPECT_TRUE(files_starting("nsclient").empty());
  EXPECT_TRUE(logger_->errors.empty());
}

TEST_F(SqliteStorageTest, the_first_put_creates_the_database) {
  store_->load();
  EXPECT_FALSE(boost::filesystem::exists(db_file()));
  // A request that reads first: the transaction it runs in starts with the put.
  PB::Storage::StorageRequestMessage request;
  add_get(request, kWeb, "ctx");
  add_put(request, kWeb, "ctx", "key", "value");
  add_get(request, kWeb, "ctx");
  const auto response = run(request);
  ASSERT_EQ(3, response.payload_size());
  EXPECT_EQ(0, response.payload(0).get().entry_size());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, response.payload(1).result().code());
  EXPECT_EQ(1, response.payload(2).get().entry_size());

  raw_db db(db_file());
  EXPECT_EQ("value", db.one("SELECT CAST(value AS TEXT) FROM entries WHERE key = 'key'"));
  reopen();
  EXPECT_EQ((kv{{"key", "value"}}), get(kWeb, "ctx"));
}

TEST_F(SqliteStorageTest, a_first_transaction_that_is_rolled_back_stores_nothing) {
  store_->load();
  const nsclient::core::storage_owner web("WEBServer", "");
  {
    storage_manager::transaction tx(*store_);
    ASSERT_TRUE(tx.active());
    EXPECT_TRUE(store_->put(web, make_entry("ctx", "key", "value")));
    // Read back inside the transaction, then left without a commit.
    EXPECT_EQ((kv{{"key", "value"}}), as_map(store_->get(web, "ctx")));
  }
  EXPECT_TRUE(get(kWeb, "ctx").empty());
  // A transaction with nothing in it commits, and still creates nothing new.
  {
    storage_manager::transaction tx(*store_);
    EXPECT_TRUE(tx.commit());
  }
  // ...and the store works afterwards.
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put(kWeb, "ctx", "key", "value").payload(0).result().code());
  EXPECT_EQ((kv{{"key", "value"}}), get(kWeb, "ctx"));
  raw_db db(db_file());
  EXPECT_EQ("1", db.one("SELECT count(*) FROM entries"));
}

// ----- lifetime, metadata and expiry -----------------------------------------

namespace {
const std::int64_t kT0 = 1700000000;  // any fixed time
typedef nsclient::core::storage_sqlite_backend sqlite_backend;
}  // namespace

TEST_F(SqliteStorageTest, a_get_reports_when_an_entry_was_created_written_and_read) {
  now_ = kT0;
  put(kWeb, "ctx", "key", "first");
  now_ = kT0 + 10;
  auto entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(PB::Storage::Storage::Entry::PERSISTENT, entries.front().lifetime());
  EXPECT_EQ(0, entries.front().ttl_seconds());
  EXPECT_EQ(kT0, entries.front().created());
  EXPECT_EQ(kT0, entries.front().last_written());
  EXPECT_EQ(kT0 + 10, entries.front().last_read());
  EXPECT_EQ(0, entries.front().expires());

  // Written over: created stays, last_written moves.
  now_ = kT0 + 100;
  put(kWeb, "ctx", "key", "second");
  entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("second", entries.front().value());
  EXPECT_EQ(kT0, entries.front().created());
  EXPECT_EQ(kT0 + 100, entries.front().last_written());
  EXPECT_EQ(kT0 + 100, entries.front().last_read());
  // A persistent entry never expires.
  now_ = kT0 + 100LL * 365 * 24 * 3600;
  EXPECT_EQ((kv{{"key", "second"}}), get(kWeb, "ctx"));
}

TEST_F(SqliteStorageTest, a_transient_entry_expires_when_it_has_not_been_used_for_its_ttl) {
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "unused", "a", 100));
  put_entry(kWeb, transient_entry("other", "read", "b", 100));
  put(kWeb, "ctx", "kept", "persistent");
  {
    raw_db db(db_file());
    EXPECT_EQ("1|100|<null>", db.one("SELECT lifetime || '|' || ttl_seconds || '|' || coalesce(last_read, '<null>') FROM entries WHERE key = 'unused'"));
  }
  // Not read in between: gone once its TTL has passed since the put...
  now_ = kT0 + 99;
  {
    raw_db db(db_file());
    EXPECT_EQ("<null>", db.one("SELECT coalesce(last_read, '<null>') FROM entries WHERE key = 'unused'"));
  }
  now_ = kT0 + 100;
  EXPECT_EQ((kv{{"kept", "persistent"}}), get(kWeb, "ctx"));

  // ...while reading one is using it: each read pushes its expiry out.
  now_ = kT0 + 90;
  auto entries = get_entries(kWeb, "other");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(PB::Storage::Storage::Entry::TRANSIENT, entries.front().lifetime());
  EXPECT_EQ(100, entries.front().ttl_seconds());
  EXPECT_EQ(kT0 + 90, entries.front().last_read());
  EXPECT_EQ(kT0 + 190, entries.front().expires());
  now_ = kT0 + 189;
  entries = get_entries(kWeb, "other");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(kT0 + 289, entries.front().expires());
  now_ = kT0 + 289;
  EXPECT_TRUE(get(kWeb, "other").empty());
  EXPECT_TRUE(logger_->errors.empty());
}

TEST_F(SqliteStorageTest, a_transient_put_without_a_ttl_gets_the_default_of_30_days) {
  EXPECT_EQ(30LL * 24 * 60 * 60, nsclient::core::storage_backend::default_ttl_seconds);
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "key", "value"));
  {
    raw_db db(db_file());
    EXPECT_EQ(std::to_string(nsclient::core::storage_backend::default_ttl_seconds), db.one("SELECT ttl_seconds FROM entries"));
  }
  now_ = kT0 + nsclient::core::storage_backend::default_ttl_seconds - 1;
  auto entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(nsclient::core::storage_backend::default_ttl_seconds, entries.front().ttl_seconds());
  EXPECT_EQ(now_ + nsclient::core::storage_backend::default_ttl_seconds, entries.front().expires());
  // A negative TTL is no TTL.
  put_entry(kWeb, transient_entry("ctx", "negative", "value", -5));
  raw_db db(db_file());
  EXPECT_EQ(std::to_string(nsclient::core::storage_backend::default_ttl_seconds), db.one("SELECT ttl_seconds FROM entries WHERE key = 'negative'"));
}

TEST_F(SqliteStorageTest, a_read_is_recorded_at_most_once_a_minute) {
  ASSERT_EQ(60, sqlite_backend::last_read_granularity_seconds);
  now_ = kT0;
  put(kWeb, "ctx", "key", "value");
  auto last_read = [this]() {
    raw_db db(db_file());
    return db.one("SELECT coalesce(last_read, '<null>') FROM entries");
  };
  EXPECT_EQ("<null>", last_read());
  // The first read is recorded whenever it is.
  get(kWeb, "ctx");
  EXPECT_EQ(std::to_string(kT0), last_read());
  // Within the granularity, nothing is written - and the answer says what
  // the store holds.
  now_ = kT0 + 59;
  auto entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(kT0, entries.front().last_read());
  EXPECT_EQ(std::to_string(kT0), last_read());
  now_ = kT0 + 60;
  entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ(kT0 + 60, entries.front().last_read());
  EXPECT_EQ(std::to_string(kT0 + 60), last_read());
  // A clock that went back records nothing either.
  now_ = kT0;
  get(kWeb, "ctx");
  EXPECT_EQ(std::to_string(kT0 + 60), last_read());
}

// A transient entry's expiry is counted from last_read, so a read inside the
// granularity still has to be recorded or the entry expires while in use.
TEST_F(SqliteStorageTest, every_read_of_a_transient_entry_counts_toward_its_expiry) {
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "key", "value", 30));
  // Polled every ten seconds, well inside the 60 s granularity.
  for (int t = 10; t <= 200; t += 10) {
    now_ = kT0 + t;
    const auto entries = get_entries(kWeb, "ctx");
    ASSERT_EQ(1u, entries.size()) << "at " << t;
    EXPECT_EQ(now_, entries.front().last_read());
    EXPECT_EQ(now_ + 30, entries.front().expires());
  }
  {
    raw_db db(db_file());
    EXPECT_EQ(std::to_string(kT0 + 200), db.one("SELECT last_read FROM entries"));
  }
  // Left alone, it goes when it said it would.
  now_ = kT0 + 229;
  EXPECT_EQ(1u, get_entries(kWeb, "ctx").size());
  now_ = kT0 + 259;
  EXPECT_TRUE(get(kWeb, "ctx").empty());
}

// A read is a use of what it returns, and of nothing else in the context.
TEST_F(SqliteStorageTest, reading_one_key_does_not_keep_the_rest_of_its_context_alive) {
  now_ = kT0;
  put(kWeb, "state", "last_run", "1");
  put_entry(kWeb, transient_entry("state", "token", "t", 100));
  auto get_key = [this](const std::string &key) {
    PB::Storage::StorageRequestMessage request;
    auto *payload = request.add_payload();
    payload->set_plugin_id(kWeb);
    payload->mutable_get()->set_context("state");
    payload->mutable_get()->set_key(key);
    const auto response = run(request);
    kv ret;
    for (const auto &p : response.payload()) {
      EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, p.result().code());
      for (const auto &e : p.get().entry()) ret[e.key()] = e.value();
    }
    return ret;
  };
  // The other key is read every minute; the token never is.
  for (int t = 60; t <= 120; t += 60) {
    now_ = kT0 + t;
    EXPECT_EQ((kv{{"last_run", "1"}}), get_key("last_run"));
  }
  {
    raw_db db(db_file());
    EXPECT_EQ("<null>", db.one("SELECT coalesce(last_read, '<null>') FROM entries WHERE key = 'token'"));
  }
  EXPECT_TRUE(get_key("token").empty());
  EXPECT_TRUE(get_key("no such key").empty());
  EXPECT_EQ((kv{{"last_run", "1"}}), get(kWeb, "state"));

  // Reading the whole context is a use of everything in it.
  put_entry(kWeb, transient_entry("state", "token", "t", 100));
  for (int t = 180; t <= 480; t += 60) {
    now_ = kT0 + t;
    EXPECT_EQ((kv{{"last_run", "1"}, {"token", "t"}}), get(kWeb, "state")) << "at " << t;
  }
}

// An entry of the module's own that has expired but not been deleted yet must
// not stand in for the one an import brings in under the same key.
TEST_F(SqliteStorageTest, an_expired_entry_does_not_win_over_an_imported_one) {
  now_ = kT0;
  put_entry(kWeb, transient_entry("web.sessions", "sessions", "expired", 100));
  // An older agent's file turns up, and is imported while the entry is
  // still alive, so the prune at open leaves it.
  storage_test::write_store_file(legacy_file(), 2, {{"WEBServer", "web.sessions", "sessions", "imported"}});
  now_ = kT0 + 50;
  reopen();
  {
    raw_db db(db_file());
    EXPECT_EQ("2", db.one("SELECT count(*) FROM entries"));
  }
  // It expires before the module's first call (and before the next prune).
  now_ = kT0 + 150;
  EXPECT_EQ((kv{{"sessions", "imported"}}), get(kWeb, "web.sessions"));
  raw_db db(db_file());
  EXPECT_EQ("1", db.one("SELECT count(*) FROM entries"));
}

TEST_F(SqliteStorageTest, a_put_replaces_the_lifetime) {
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "key", "transient", 100));
  // Written again without a lifetime: persistent, for good.
  put(kWeb, "ctx", "key", "persistent");
  {
    raw_db db(db_file());
    EXPECT_EQ("0|<null>", db.one("SELECT lifetime || '|' || coalesce(ttl_seconds, '<null>') FROM entries"));
  }
  now_ = kT0 + 1000;
  EXPECT_EQ((kv{{"key", "persistent"}}), get(kWeb, "ctx"));
  // ...and the other way round, with the TTL the latest put gave.
  put_entry(kWeb, transient_entry("ctx", "key", "transient again", 50));
  now_ = kT0 + 1049;
  auto entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("transient again", entries.front().value());
  EXPECT_EQ(50, entries.front().ttl_seconds());
  EXPECT_EQ(kT0, entries.front().created());
  now_ = kT0 + 1049 + 50;
  EXPECT_TRUE(get(kWeb, "ctx").empty());
}

TEST_F(SqliteStorageTest, an_expired_entry_is_never_returned_and_is_deleted_lazily) {
  ASSERT_EQ(3600, sqlite_backend::prune_interval_seconds);
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "key", "value", 100));
  put(kWeb, "ctx", "kept", "persistent");
  auto rows = [this]() {
    raw_db db(db_file());
    return db.one("SELECT count(*) FROM entries");
  };
  // Expired, but the store was opened (and pruned) at kT0: the row stays
  // until the next prune is due, and is not handed out meanwhile.
  now_ = kT0 + 200;
  EXPECT_EQ((kv{{"kept", "persistent"}}), get(kWeb, "ctx"));
  EXPECT_TRUE(store_->claim_legacy(nsclient::core::storage_owner("WEBServer", ""), "ctx").empty());
  EXPECT_EQ("2", rows());
  logger_->debugs.clear();
  // The first operation once the interval has passed deletes it.
  now_ = kT0 + 3600;
  EXPECT_EQ((kv{{"kept", "persistent"}}), get(kWeb, "ctx"));
  EXPECT_EQ("1", rows());
  bool logged = false;
  for (const std::string &line : logger_->debugs) logged = logged || line.find("deleted 1 expired entries") != std::string::npos;
  EXPECT_TRUE(logged);
  // An owner left with nothing stays: only entries expire.
  raw_db db(db_file());
  EXPECT_EQ("1", db.one("SELECT count(*) FROM owners"));
}

TEST_F(SqliteStorageTest, expired_entries_are_deleted_when_the_store_is_opened) {
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "key", "value", 100));
  put_entry(kLogA, transient_entry("ctx", "fresh", "value", 1000));
  put(kWeb, "ctx", "kept", "persistent");
  store_->close();
  now_ = kT0 + 100;
  store_ = make_store();
  store_->load();
  raw_db db(db_file());
  EXPECT_EQ((std::vector<std::string>{"fresh", "kept"}), db.column("SELECT key FROM entries ORDER BY key"));
}

TEST_F(SqliteStorageTest, an_expired_entry_written_again_is_a_new_entry) {
  now_ = kT0;
  put_entry(kWeb, transient_entry("ctx", "key", "old", 100));
  get(kWeb, "ctx");
  now_ = kT0 + 200;
  put_entry(kWeb, transient_entry("ctx", "key", "new", 100));
  const auto entries = get_entries(kWeb, "ctx");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("new", entries.front().value());
  EXPECT_EQ(kT0 + 200, entries.front().created());
  EXPECT_EQ(kT0 + 200, entries.front().last_written());
  EXPECT_EQ(kT0 + 200, entries.front().last_read());
}

// Expired is as good as not there, for the claim of pre-upgrade entries too:
// a module whose own entries in the context have all expired takes them over,
// keys it had included, while an own_only read takes nothing.
TEST_F(SqliteStorageTest, a_module_whose_own_entries_expired_claims_pre_upgrade_entries) {
  storage_test::write_store_file(legacy_file(), 1, {{"CheckSystem", "web.sessions", "sessions", "old-web-state"}});
  now_ = kT0;
  store_->load();
  put_entry(kWeb, transient_entry("web.sessions", "sessions", "mine", 100));
  EXPECT_EQ((kv{{"sessions", "mine"}}), get(kWeb, "web.sessions"));
  now_ = kT0 + 300;
  EXPECT_TRUE(get(kWeb, "web.sessions", true).empty());
  const auto entries = get_entries(kWeb, "web.sessions");
  ASSERT_EQ(1u, entries.size());
  EXPECT_EQ("old-web-state", entries.front().value());
  EXPECT_EQ(PB::Storage::Storage::Entry::PERSISTENT, entries.front().lifetime());
  EXPECT_TRUE(logger_->errors.empty());
  raw_db db(db_file());
  EXPECT_EQ("WEBServer||old-web-state", db.one("SELECT plugin || '|' || alias || '|' || CAST(value AS TEXT) FROM owners JOIN entries ON owner_id = id"));
}

TEST_F(SqliteStorageTest, a_rolled_back_request_leaves_the_lifetime_as_it_was) {
  now_ = kT0;
  put(kWeb, "ctx", "key", "persistent");
  {
    raw_db db(db_file());
    db.exec("CREATE TRIGGER refuse_boom BEFORE INSERT ON entries WHEN NEW.key = 'boom' BEGIN SELECT RAISE(ABORT, 'refused by the test'); END");
  }
  PB::Storage::StorageRequestMessage request;
  auto *payload = request.add_payload();
  payload->set_plugin_id(kWeb);
  payload->mutable_put()->mutable_entry()->CopyFrom(transient_entry("ctx", "key", "transient", 10));
  add_put(request, kWeb, "ctx", "boom", "refused");
  const auto response = run(request);
  ASSERT_EQ(2, response.payload_size());
  EXPECT_EQ(PB::Common::Result_StatusCodeType_STATUS_ERROR, response.payload(0).result().code());
  raw_db db(db_file());
  EXPECT_EQ("persistent|0|<null>", db.one("SELECT CAST(value AS TEXT) || '|' || lifetime || '|' || coalesce(ttl_seconds, '<null>') FROM entries"));
  now_ = kT0 + 1000;
  EXPECT_EQ((kv{{"key", "persistent"}}), get(kWeb, "ctx"));
}

// What reaches a module through a request: every field of the entry, as the
// store holds it.
TEST_F(SqliteStorageTest, lifetime_and_metadata_go_through_the_request_handler) {
  now_ = kT0;
  auto entry = transient_entry("web.sessions", "sessions", "web-state", 3600);
  entry.set_private_data(true);
  entry.set_created(1);
  entry.set_expires(2);
  ASSERT_EQ(PB::Common::Result_StatusCodeType_STATUS_OK, put_entry(kWeb, entry, true).payload(0).result().code());
  now_ = kT0 + 120;
  const auto entries = get_entries(kWeb, "web.sessions");
  ASSERT_EQ(1u, entries.size());
  const auto &e = entries.front();
  EXPECT_EQ("web.sessions", e.context());
  EXPECT_EQ("sessions", e.key());
  EXPECT_EQ("web-state", e.value());
  EXPECT_TRUE(e.private_data());
  EXPECT_EQ(PB::Storage::Storage::Entry::TRANSIENT, e.lifetime());
  EXPECT_EQ(3600, e.ttl_seconds());
  EXPECT_EQ(kT0, e.created());
  EXPECT_EQ(kT0, e.last_written());
  EXPECT_EQ(kT0 + 120, e.last_read());
  EXPECT_EQ(kT0 + 120 + 3600, e.expires());
  // ...and the same once serialised, as the response travels to a module.
  PB::Storage::Storage::Entry parsed;
  ASSERT_TRUE(parsed.ParseFromString(e.SerializeAsString()));
  EXPECT_EQ(PB::Storage::Storage::Entry::TRANSIENT, parsed.lifetime());
  EXPECT_EQ(kT0 + 120 + 3600, parsed.expires());
}

// Expiry adds nothing to a store that has nothing in it: reading still
// creates no database.
TEST_F(SqliteStorageTest, a_read_of_nothing_stored_still_creates_nothing_with_a_clock) {
  now_ = kT0;
  store_->load();
  EXPECT_TRUE(get(kWeb, "ctx").empty());
  now_ = kT0 + 10 * sqlite_backend::prune_interval_seconds;
  EXPECT_TRUE(get(kWeb, "ctx").empty());
  store_->close();
  EXPECT_TRUE(files_starting("nsclient").empty());
}

#endif  // NSCP_HAVE_SQLITE

}  // namespace

#ifdef WIN32
// Whether this can be restricted depends on who runs the test. Either way
// there is a folder, this process can still use it, and one that could not be
// restricted is not passed off as one that was.
TEST(StorageFiles, a_store_folder_is_restricted_or_said_not_to_be) {
  const boost::filesystem::path parent = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-storage-folder-%%%%-%%%%");
  const boost::filesystem::path folder = parent / "storage";
  std::vector<std::string> lines;
  std::string error;
  ASSERT_TRUE(nsclient::core::storage_files::create_folder(folder.string(), true, "", error, [&lines](const std::string &line) { lines.push_back(line); }))
      << error;
  bool said_open = false;
  for (const std::string &line : lines) {
    if (line.find("without administrator rights") != std::string::npos || line.find("could not restrict") != std::string::npos) said_open = true;
  }
  std::list<std::string> errors;
  EXPECT_NE(said_open, nsclient::windows_acl::is_protected(folder.string(), errors));
  std::ofstream((folder / "probe").string().c_str()) << "x";
  EXPECT_TRUE(boost::filesystem::exists(folder / "probe"));
  boost::system::error_code ec;
  boost::filesystem::remove_all(parent, ec);
}
#endif
