// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_file_backend.hpp"

#include <boost/filesystem.hpp>
#include <boost/thread/locks.hpp>
#include <ctime>
#include <file_helpers.hpp>
#include <fstream>
#include <memory>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/protobuf/io.hpp>
#include <set>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <utility>
#include <vector>

#include "storage_files.hpp"

const std::string nsclient::core::storage_backend::legacy_owner = "";

namespace {
typedef nsclient::core::storage_file_backend::storage_key storage_key;
typedef nsclient::core::storage_file_backend::storage_type storage_type;

storage_key mk_key(const std::string &owner, const std::string &context, const std::string &key = "") { return storage_key(owner, context, key); }
// Whether a stored key belongs to this owner and context. With the empty key
// sorting first, lower_bound(mk_key(owner, context)) is where they start.
bool in_context(const storage_key &k, const std::string &owner, const std::string &context) {
  return std::get<0>(k) == owner && std::get<1>(k) == context;
}
// Every entry the file store holds goes through here, from a put or from the
// file. The file store keeps everything for good and records no times, so the
// lifetime, TTL and metadata fields are dropped: a get then answers
// PERSISTENT and 0 (see storage_backend), and save() writes the blocks an
// older agent writes - nothing it would carry along without honouring it.
nsclient::core::storage_file_backend::storage_item mk_item(const std::string &owner, const PB::Storage::Storage_Entry &entry) {
  nsclient::core::storage_file_backend::storage_item item;
  item.owner = owner;
  item.entry.CopyFrom(entry);
  item.entry.clear_lifetime();
  item.entry.clear_ttl_seconds();
  item.entry.clear_created();
  item.entry.clear_last_written();
  item.entry.clear_last_read();
  item.entry.clear_expires();
  return item;
}

enum class chunk_result { ok, unparsed, missing };
// `missing` when the stream ran out (a truncated file: nothing after this can
// be read either); `unparsed` when the chunk was all there but did not parse
// cleanly (a string that is not UTF-8), with whatever did parse left in obj.
template <typename T>
chunk_result read_chunk(::google::protobuf::io::CodedInputStream &stream, T &obj) {
  uint32_t size = 0;
  if (!stream.ReadVarint32(&size)) return chunk_result::missing;
  std::string tmp;
  if (!stream.ReadString(&tmp, static_cast<int>(size))) return chunk_result::missing;
  return obj.ParseFromString(tmp) ? chunk_result::ok : chunk_result::unparsed;
}

template <typename T>
bool write_chunk(::google::protobuf::io::CodedOutputStream &stream, const T &obj) {
  std::string tmp;
  obj.SerializeToString(&tmp);
  stream.WriteVarint32(static_cast<uint32_t>(tmp.size()));
  stream.WriteString(tmp);
  return true;
}
}  // namespace

nsclient::core::storage_file_backend::storage_file_backend(path_instance path, logging::logger_instance logger, std::string file, std::string tmp_file)
    : path_(std::move(path)),
      logger_(std::move(logger)),
      file_(std::move(file)),
      tmp_file_(std::move(tmp_file)),
      standalone_(false),
      has_changed_(false),
      admin_loaded_(false),
      admin_read_(0) {}

std::unique_ptr<nsclient::core::storage_file_backend> nsclient::core::storage_file_backend::standalone(path_instance path, logging::logger_instance logger,
                                                                                                       std::string file) {
  const std::string tmp = file + ".tmp";
  std::unique_ptr<storage_file_backend> backend(new storage_file_backend(std::move(path), std::move(logger), std::move(file), tmp));
  backend->standalone_ = true;
  return backend;
}

void nsclient::core::storage_file_backend::load() { read(); }

nsclient::core::storage_file_backend::read_status nsclient::core::storage_file_backend::read() {
  // load() runs at boot before any plugin exists, so it does not overlap
  // put()/get(). save() no longer has that guarantee: a plugin can ask for one
  // from its own thread while requests are being served (the put `flush`
  // flag), which is exactly what the locking here and in save() is for.
  boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get write-mutex.");
    return read_status::incomplete;
  }

  const std::string file = get_filename();
  {
    // Something else under that name (a directory) opens as an empty stream
    // on some platforms, which would read as "nothing stored".
    boost::system::error_code ec;
    const boost::filesystem::file_type type = boost::filesystem::status(file, ec).type();
    if (type != boost::filesystem::file_not_found && type != boost::filesystem::regular_file && type != boost::filesystem::status_error) {
      LOG_ERROR_CORE("Failed to read storage: " + file + " is not a file");
      return read_status::incomplete;
    }
  }
  std::ifstream in(file.c_str(), std::ios::in | std::ios::binary);
  if (!in.is_open()) {
    // A fresh install has no file: an empty store, and nothing to say. A
    // file that is there and cannot be opened (another account's, 0600) is
    // not that: what it holds was not read.
    boost::system::error_code ec;
    const boost::filesystem::file_status status = boost::filesystem::status(file, ec);
    if (status.type() == boost::filesystem::file_not_found) return read_status::missing;
    LOG_ERROR_CORE("Failed to read storage: " + file + " could not be opened");
    return read_status::incomplete;
  }
  if (in.peek() == std::ifstream::traits_type::eof() && !in.bad()) {
    // An empty file holds nothing, which is not the same as holding
    // something that could not be read.
    return read_status::complete;
  }

  std::unique_ptr<google::protobuf::io::ZeroCopyInputStream> raw_in(new ::google::protobuf::io::IstreamInputStream(&in));
  std::unique_ptr<google::protobuf::io::CodedInputStream> coded_in(new ::google::protobuf::io::CodedInputStream(raw_in.get()));

  ::PB::Storage::Storage::File header;
  if (read_chunk(*coded_in, header) != chunk_result::ok) {
    LOG_ERROR_CORE("Failed to read storage: " + file + " has no readable header");
    return read_status::incomplete;
  }
  // A file older than version 2 was written while every request resolved to
  // the plugin with id 0, so its owners are not the modules the entries
  // belong to. Hold them all under the legacy owner; each module claims its
  // own contexts on its first read (claim_legacy).
  const bool legacy = header.version() < file_version;
  long long read = 0;
  read_status status = read_status::complete;
  for (long long i = 0; i < header.entries(); i++) {
    ::PB::Storage::Storage::Block block;
    const chunk_result result = read_chunk(*coded_in, block);
    if (result == chunk_result::missing) {
      // The rest is not there to be had (a truncated file): stop rather than
      // count up to whatever the header claims.
      LOG_ERROR_CORE("Failed to read block " + str::xtos(i) + " of " + str::xtos(header.entries()) + " from storage, the rest is lost.");
      status = read_status::incomplete;
      break;
    }
    if (result == chunk_result::unparsed) {
      // Kept as it always was, with whatever did parse: the next block starts
      // where this one ended all the same.
      LOG_ERROR_CORE("Block " + str::xtos(i) + " of storage did not parse cleanly (" + block.entry().context() + "/" + block.entry().key() + ")");
    }
    const std::string owner = legacy ? legacy_owner : block.owner();
    storage_[mk_key(owner, block.entry().context(), block.entry().key())] = mk_item(owner, block.entry());
    read++;
  }
  // Loading a legacy file marks the store changed, so the next save writes
  // the new version even if no module has claimed anything yet.
  has_changed_ = legacy && read > 0;
  return status;
}

bool nsclient::core::storage_file_backend::put(const storage_owner &owner, const ::PB::Storage::Storage_Entry &entry) {
  boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get write-mutex.");
    return false;
  }
  const std::string name = owner.name();
  storage_[mk_key(name, entry.context(), entry.key())] = mk_item(name, entry);
  has_changed_ = true;
  return true;
}

bool nsclient::core::storage_file_backend::try_get(const storage_owner &owner, const std::string &context, const std::string &key, entry_list &entries) {
  boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get read-mutex.");
    return false;
  }
  const std::string name = owner.name();
  for (storage_type::const_iterator it = storage_.lower_bound(mk_key(name, context)); it != storage_.end() && in_context(it->first, name, context); ++it) {
    if (key.empty() || it->second.entry.key() == key) entries.push_back(it->second.entry);
  }
  return true;
}

nsclient::core::storage_backend::entry_list nsclient::core::storage_file_backend::claim_legacy(const storage_owner &owner, const std::string &context) {
  entry_list ret;
  const std::string name = owner.name();
  if (name == legacy_owner) {
    return ret;
  }
  boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get write-mutex.");
    return ret;
  }
  const storage_type::const_iterator own = storage_.lower_bound(mk_key(name, context));
  if (own != storage_.end() && in_context(own->first, name, context)) {
    return ret;
  }
  storage_type::iterator it = storage_.lower_bound(mk_key(legacy_owner, context));
  while (it != storage_.end() && in_context(it->first, legacy_owner, context)) {
    const ::PB::Storage::Storage_Entry entry = it->second.entry;
    it = storage_.erase(it);
    storage_[mk_key(name, entry.context(), entry.key())] = mk_item(name, entry);
    ret.push_back(entry);
  }
  if (!ret.empty()) {
    has_changed_ = true;
    LOG_INFO_CORE("Storage: moved " + str::xtos(ret.size()) + " entries of " + context + " from the shared pre-upgrade store to " + name);
  }
  return ret;
}

void nsclient::core::storage_file_backend::for_each(const std::function<void(const std::string &, const PB::Storage::Storage_Entry &)> &fn) {
  boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get read-mutex.");
    return;
  }
  for (const storage_type::value_type &v : storage_) {
    fn(v.second.owner, v.second.entry);
  }
}

bool nsclient::core::storage_file_backend::save() {
  // One saver at a time: everything below writes the same nsclient.tmp and
  // then renames it over nsclient.db, and the store lock taken inside is
  // shared, so it does not keep two savers apart. A plugin can ask for a
  // save from its own thread (the put `flush` flag), so this is a real race
  // rather than a hypothetical one.
  boost::lock_guard<boost::mutex> saveLock(save_mutex_);
  try {
    {
      // Shared rather than exclusive: this only reads storage_ (and
      // has_changed_), so concurrent get()s are fine - it is a concurrent
      // put() rebalancing the map mid-iteration that has to be excluded.
      boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
      if (!readLock.owns_lock()) {
        LOG_ERROR_CORE("FATAL ERROR: Could not get read-mutex, storage not saved.");
        return false;
      }
      if (!has_changed_) {
        return true;
      }
      std::string file = get_tmp_name();
      std::string path = file_helpers::meta::get_path(file);
      if (!file_helpers::checks::is_file(path)) {
        boost::filesystem::create_directories(path);
      }
      // Readable by its owner only from the start, and so is the file it
      // replaces. A leftover of a save that was cut short is made so.
      {
        bool created = false;
        std::string error;
        if (!storage_files::create_private(file, created, error)) {
          LOG_ERROR_CORE("Failed to save storage: " + error);
          return false;
        }
        if (!created) storage_files::make_private(file, [this](const std::string &line) { LOG_WARN_CORE("Storage: " + line); });
      }
      std::ofstream out(file.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
      if (!out.is_open()) {
        LOG_ERROR_CORE("Failed to save storage: could not open " + file);
        return false;
      }

      typedef std::shared_ptr<google::protobuf::io::ZeroCopyOutputStream> istr_type;
      typedef std::shared_ptr<google::protobuf::io::CodedOutputStream> codedstr_type;
      istr_type raw_out = istr_type(new ::google::protobuf::io::OstreamOutputStream(&out));
      codedstr_type coded_out = codedstr_type(new ::google::protobuf::io::CodedOutputStream(raw_out.get()));

      ::PB::Storage::Storage::File header;
      header.set_version(file_version);
      header.set_entries(storage_.size());
      if (!write_chunk<>(*coded_out, header)) {
        LOG_ERROR_CORE("Failed to write header to storage.");
        return false;
      }

      for (const storage_type::value_type &v : storage_) {
        ::PB::Storage::Storage::Block block;
        block.set_owner(v.second.owner);
        block.mutable_entry()->CopyFrom(v.second.entry);
        if (!write_chunk(*coded_out, block)) {
          LOG_ERROR_CORE("Failed to write block to storage.");
          return false;
        }
      }
      // The protobuf streams buffer, and hand what they hold to the file as
      // they are destroyed: let them go, then ask the file whether all of it
      // arrived. A full disk shows up here and nowhere earlier, and renaming
      // a short file over nsclient.db would lose what the old one held.
      coded_out.reset();
      raw_out.reset();
      out.close();
      if (out.fail()) {
        LOG_ERROR_CORE("Failed to save storage: could not write " + file);
        return false;
      }
      const storage_files::reporter warn = [this](const std::string &line) { LOG_WARN_CORE("Storage: " + line); };
      if (standalone_) storage_files::copy_access(get_filename(), file, warn);
      const std::string handoff = hand_to_directory_owner(file);
      if (!handoff.empty()) LOG_ERROR_CORE("Storage: " + handoff);
    }
    boost::filesystem::rename(get_tmp_name(), get_filename());
    return true;
  } catch (const std::exception &e) {
    LOG_ERROR_CORE("Failed to save storage: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR_CORE("Failed to save storage: UNKNOWN EXCEPTION");
  }
  return false;
}

std::string nsclient::core::storage_file_backend::get_filename() const { return standalone_ ? file_ : path_->expand_path(file_); }
std::string nsclient::core::storage_file_backend::get_tmp_name() const { return standalone_ ? tmp_file_ : path_->expand_path(tmp_file_); }

std::string nsclient::core::storage_file_backend::hand_to_directory_owner(const std::string &file) const {
  // Written by a root run (`sudo nscp storage ...`), the file would be root's
  // and the service could no longer read it. Nothing on Windows: the file is
  // in the profile of whoever runs this, never in the service's.
  if (standalone_) return std::string();
#ifdef WIN32
  static_cast<void>(file);
  return std::string();
#else
  const std::string folder = boost::filesystem::path(file).parent_path().string();
  std::string error;
  if (socket_helpers::adopt_file_owner(file, folder, error) == socket_helpers::owner_handoff::failed) {
    // The name it ends up under is the one to repair.
    return error + ". The service may not be able to read its store; fix it with: " + socket_helpers::chown_repair_hint(get_filename(), folder, false);
  }
  storage_files::share_with_folder_group(file, [this](const std::string &line) { LOG_WARN_CORE("Storage: " + line); });
  return socket_helpers::service_access_warning({folder, file}, folder, true);
#endif
}

// ----- storage_admin (`nscp storage`) ----------------------------------------

namespace {
typedef nsclient::core::storage_admin_result admin_result;
typedef nsclient::core::storage_admin_result::code_type admin_code;

std::int64_t unix_now() { return static_cast<std::int64_t>(std::time(nullptr)); }

nsclient::core::storage_record to_record(const nsclient::core::storage_file_backend::storage_item &item) {
  // Known by its name only, as the SQLite store keeps an owner imported from
  // this file until a module adopts it.
  nsclient::core::storage_record r;
  r.alias = item.owner;
  r.entry.CopyFrom(item.entry);
  return r;
}

std::string entry_name(const std::string &owner, const std::string &context, const std::string &key) {
  return nsclient::core::describe_owner("", owner, true) + " / " + context + " / " + key;
}

// The owners that hold something.
std::set<std::string> owner_names(const storage_type &storage) {
  std::set<std::string> ret;
  for (const storage_type::value_type &v : storage) ret.insert(std::get<0>(v.first));
  return ret;
}
std::size_t owners_gone(const storage_type &before, const storage_type &after) {
  const std::set<std::string> a = owner_names(before);
  const std::set<std::string> b = owner_names(after);
  std::size_t count = 0;
  for (const std::string &name : a) {
    if (b.find(name) == b.end()) count++;
  }
  return count;
}
}  // namespace

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_load(const bool write, const bool create) {
  if (!admin_loaded_) {
    admin_read_ = static_cast<int>(read());
    admin_loaded_ = true;
  }
  const read_status status = static_cast<read_status>(admin_read_);
  if (status == read_status::incomplete) {
    if (write) {
      return admin_result::make(admin_code::failed,
                                get_filename() + " could not be read to the end; it is not changed, since writing it back would lose what could not be read");
    }
    return admin_result::make(admin_code::ok, get_filename() + " could not be read to the end: only what could be read is shown");
  }
  if (status == read_status::missing && !create) {
    return admin_result::make(admin_code::nothing_stored,
                              "no store at " + get_filename() + (standalone_ ? "" : ": the agent has not stored anything yet, or it is elsewhere"));
  }
  return admin_result::success();
}

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_save(storage_type updated) {
  {
    boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!writeLock.owns_lock()) return admin_result::make(admin_code::failed, "could not get the storage mutex");
    storage_.swap(updated);
    has_changed_ = true;
  }
  if (!save()) return admin_result::make(admin_code::failed, "could not write " + get_filename() + " (see the error above)");
  return admin_result::success();
}

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_list(const storage_selection &selection, bool, record_list &records) {
  const admin_result loaded = admin_load(false);
  if (!loaded.ok()) return loaded;
  boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) return admin_result::make(admin_code::failed, "could not get the storage mutex");
  // Nothing expires here, so there is nothing expired to include.
  for (const storage_type::value_type &v : storage_) {
    if (selection.matches("", v.second.owner, v.second.entry.context(), v.second.entry.key(), true)) records.push_back(to_record(v.second));
  }
  return loaded;
}

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_delete(const storage_selection &selection, const bool dry_run,
                                                                                        storage_change_report &report) {
  const admin_result loaded = admin_load(true);
  if (!loaded.ok()) return loaded;
  storage_type updated;
  {
    boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) return admin_result::make(admin_code::failed, "could not get the storage mutex");
    for (const storage_type::value_type &v : storage_) {
      if (selection.matches("", v.second.owner, v.second.entry.context(), v.second.entry.key(), true)) {
        report.changed++;
      } else {
        updated.insert(v);
      }
    }
    report.owners_removed = owners_gone(storage_, updated);
  }
  if (dry_run || report.changed == 0) return admin_result::success();
  return admin_save(updated);
}

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_move(const storage_move &request, const bool dry_run,
                                                                                      storage_change_report &report) {
  const admin_result loaded = admin_load(true);
  if (!loaded.ok()) return loaded;
  storage_type updated;
  {
    boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) return admin_result::make(admin_code::failed, "could not get the storage mutex");
    std::vector<storage_type::const_iterator> moving;
    for (storage_type::const_iterator it = storage_.begin(); it != storage_.end(); ++it) {
      if (request.from.matches("", it->second.owner, it->second.entry.context(), it->second.entry.key(), true)) moving.push_back(it);
    }
    if (moving.empty()) return admin_result::make(admin_code::refused, "nothing is stored under that selection");
    const std::string source = moving.front()->second.owner;
    for (const storage_type::const_iterator &it : moving) {
      if (it->second.owner != source) {
        return admin_result::make(admin_code::refused, "the selection matches more than one owner (" + describe_owner("", source, true) + ", " +
                                                           describe_owner("", it->second.owner, true) + ", ...): name the one to rename");
      }
    }
    // One name per owner: the alias when one is given, else the module.
    const std::string target =
        request.to_plugin || request.to_alias ? storage_owner(request.to_plugin.get_value_or(""), request.to_alias.get_value_or("")).name() : source;
    if (target.empty() && !source.empty()) {
      // ("", "") is the legacy owner here, not "the same module, no alias".
      return admin_result::make(admin_code::refused,
                                "this store knows an owner by one name (the alias, or the module when there is none): with --to-alias \"\" give the "
                                "module as --to-plugin");
    }
    updated = storage_;
    std::vector<std::pair<storage_key, storage_item>> moved;
    for (const storage_type::const_iterator &it : moving) {
      PB::Storage::Storage_Entry entry = it->second.entry;
      if (request.to_context) entry.set_context(request.to_context.value());
      if (request.to_key) entry.set_key(request.to_key.value());
      const storage_key to = mk_key(target, entry.context(), entry.key());
      if (to == it->first) return admin_result::make(admin_code::refused, "the target is the entry itself: nothing to rename");
      if (storage_.find(to) != storage_.end()) report.conflicts.push_back(entry_name(target, entry.context(), entry.key()));
      moved.emplace_back(to, mk_item(target, entry));
    }
    if (!report.conflicts.empty() && request.on_conflict == conflict_policy::refuse) {
      return admin_result::make(admin_code::refused, str::xtos(report.conflicts.size()) +
                                                         " of the entries to move are already stored under the target: nothing was changed. "
                                                         "--merge keeps those, --overwrite replaces them");
    }
    for (const storage_type::const_iterator &it : moving) updated.erase(it->first);
    for (const std::pair<storage_key, storage_item> &m : moved) {
      if (storage_.find(m.first) != storage_.end()) {
        if (request.on_conflict == conflict_policy::keep_target) {
          report.kept++;
          continue;
        }
        report.replaced++;
      }
      updated[m.first] = m.second;
      report.changed++;
    }
    report.owners_removed = owners_gone(storage_, updated);
  }
  if (dry_run) return admin_result::success();
  return admin_save(updated);
}

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_import(const record_list &records, const conflict_policy on_conflict,
                                                                                        const bool create, const bool dry_run,
                                                                                        storage_change_report &report) {
  const admin_result loaded = admin_load(true, create);
  if (!loaded.ok()) return loaded;
  const std::int64_t now = unix_now();
  storage_type updated;
  {
    boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) return admin_result::make(admin_code::failed, "could not get the storage mutex");
    updated = storage_;
    std::vector<std::pair<storage_key, storage_item>> planned;
    for (const storage_record &r : records) {
      PB::Storage::Storage_Entry e = r.entry;
      if (e.last_written() <= 0) e.set_last_written(now);
      // This store keeps everything for good, but an entry that had already
      // expired where it was exported is gone, and is not brought back.
      const std::int64_t expires = storage_expires_at(e);
      if (expires != 0 && expires <= now) {
        report.expired++;
        continue;
      }
      const std::string name = storage_owner(r.plugin, r.alias).name();
      const storage_key key = mk_key(name, r.entry.context(), r.entry.key());
      if (storage_.find(key) != storage_.end()) report.conflicts.push_back(entry_name(name, r.entry.context(), r.entry.key()));
      planned.emplace_back(key, mk_item(name, r.entry));
    }
    if (!report.conflicts.empty() && on_conflict == conflict_policy::refuse) {
      return admin_result::make(admin_code::refused, str::xtos(report.conflicts.size()) + " of the entries are stored already: nothing was imported");
    }
    for (const std::pair<storage_key, storage_item> &p : planned) {
      if (updated.find(p.first) != updated.end()) {
        if (on_conflict == conflict_policy::keep_target) {
          report.kept++;
          continue;
        }
        report.replaced++;
      }
      updated[p.first] = p.second;
      report.changed++;
    }
  }
  if (dry_run || report.changed == 0) return admin_result::success();
  return admin_save(updated);
}

nsclient::core::storage_admin_result nsclient::core::storage_file_backend::admin_prune(bool, storage_change_report &) {
  const admin_result loaded = admin_load(false);
  if (!loaded.ok()) return loaded;
  return admin_result::make(admin_code::ok, "nothing to do: this build's store keeps every entry, nothing expires");
}
