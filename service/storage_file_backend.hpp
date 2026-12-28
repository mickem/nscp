// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/mutex.hpp>
#include <boost/thread/shared_mutex.hpp>
#include <functional>
#include <map>
#include <memory>
#include <nsclient/logger/logger.hpp>
#include <string>
#include <tuple>

#include "path_manager.hpp"
#include "storage_admin.hpp"
#include "storage_backend.hpp"

namespace nsclient {
namespace core {

// The store as the core has always kept it: every entry in memory, read from
// ${data-path}/nsclient.db at boot and written back whole by save() (at
// shutdown, or when a put asks for a flush). Length-prefixed protobuf chunks:
// a Storage::File header, then one Storage::Block per entry.
//
// The store of a build without SQLite, and the reader the SQLite store uses
// to import a file an older agent left behind.
//
// It has no notion of an entry's age: a TRANSIENT put is kept like any other,
// nothing expires, and the metadata fields of what it returns are 0 (see
// storage_backend). They are not written to the file either.
//
// As what `nscp storage` works on (storage_admin) it reads the file, changes
// it in memory and writes it back whole. A running agent holds its own copy
// and writes that over the file at shutdown, so a change made while it runs
// is lost then: the CLI says so. Owners are known by one name only.
class storage_file_backend : public storage_backend, public storage_admin {
 public:
  // The layout save() writes. Version 1 (and 0, a missing file) predates
  // per-module owners.
  static const long long file_version = 2;

  // (owner, context, key). The three parts are kept apart rather than joined
  // with a separator: any of them may hold whatever the separator is, and as
  // one string ("app", "db.host") and ("app.db", "host") were the same entry,
  // each overwriting the other. The owner is storage_owner::name().
  typedef std::tuple<std::string, std::string, std::string> storage_key;
  struct storage_item {
    std::string owner;
    PB::Storage::Storage::Entry entry;
  };
  typedef std::map<storage_key, storage_item> storage_type;

 private:
  path_instance path_;
  logging::logger_instance logger_;
  std::string file_;
  std::string tmp_file_;
  // See standalone().
  bool standalone_;
  storage_type storage_;
  bool has_changed_;
  boost::shared_mutex m_mutexRW;
  // Serialises save() with itself. save() only reads storage_, so m_mutexRW
  // is taken shared and two savers could hold it at once - and they would
  // then both be writing nsclient.tmp before renaming it over nsclient.db.
  // A plugin can ask for a save at any time (the put `flush` flag), so that
  // is reachable rather than theoretical.
  boost::mutex save_mutex_;
  // storage_admin: whether the file was read, and how that went.
  bool admin_loaded_;
  int admin_read_;

 public:
  // `file` and `tmp_file` are path expressions (${data-path}/...), expanded
  // each time they are used so a changed data path is followed.
  storage_file_backend(path_instance path, logging::logger_instance logger, std::string file = "${data-path}/nsclient.db",
                       std::string tmp_file = "${data-path}/nsclient.tmp");
  // A file somebody named (`nscp storage --database`): `file` is the file
  // itself, not an expression, and not the agent's, so it is not handed to
  // the service's account.
  static std::unique_ptr<storage_file_backend> standalone(path_instance path, logging::logger_instance logger, std::string file);

  // How reading the file went. `incomplete` is a file that is there but could
  // not be opened, has no readable header, or ended (or failed) before the
  // entries its header counts were read: whatever was read is held, but it is
  // not all the file should have had.
  enum class read_status { missing, complete, incomplete };
  // load(), for a caller that has to know (the SQLite store's import, which
  // must not record a file as imported when it was not read).
  read_status read();
  void load() override;
  bool put(const storage_owner &owner, const PB::Storage::Storage_Entry &entry) override;
  bool try_get(const storage_owner &owner, const std::string &context, const std::string &key, entry_list &entries) override;
  entry_list claim_legacy(const storage_owner &owner, const std::string &context) override;
  bool save() override;
  void close() override {}
  bool begin() override { return true; }
  bool commit() override { return true; }
  void rollback() override {}
  bool is_transactional() const override { return false; }

  // Every entry held, with the owner it is held under (storage_owner::name(),
  // or "" for the entries of a pre-version-2 file, see legacy_owner). For the
  // SQLite store's import.
  void for_each(const std::function<void(const std::string &owner, const PB::Storage::Storage_Entry &entry)> &fn);
  std::string get_filename() const;

  // storage_admin (`nscp storage`).
  std::string kind() const override { return "file"; }
  std::string location() const override { return get_filename(); }
  bool records_metadata() const override { return false; }
  bool writes_through() const override { return false; }
  bool owners_by_name() const override { return true; }
  storage_admin_result admin_list(const storage_selection &selection, bool include_expired, record_list &records) override;
  storage_admin_result admin_delete(const storage_selection &selection, bool dry_run, storage_change_report &report) override;
  storage_admin_result admin_move(const storage_move &request, bool dry_run, storage_change_report &report) override;
  storage_admin_result admin_import(const record_list &records, conflict_policy on_conflict, bool create, bool dry_run,
                                    storage_change_report &report) override;
  storage_admin_result admin_prune(bool dry_run, storage_change_report &report) override;

 private:
  logging::logger_instance get_logger() const { return logger_; }
  std::string get_tmp_name() const;
  // Reads the file the first time. `write`: a file that could not be read
  // to the end is refused, since writing it back would lose the rest. No file
  // answers nothing_stored, unless `create`.
  storage_admin_result admin_load(bool write, bool create = false);
  // Hands what a root run wrote to the owner of the folder it is in (the
  // service's account): it is readable by its owner only. "" or what went wrong.
  std::string hand_to_directory_owner(const std::string &file) const;
  // Writes what is held back to the file, as the service account's.
  storage_admin_result admin_save(storage_type updated);
};

}  // namespace core
}  // namespace nsclient
