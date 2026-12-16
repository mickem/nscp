// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_manager.hpp"

#include <boost/thread/locks.hpp>
#include <file_helpers.hpp>
#include <fstream>
#include <nscapi/protobuf/io.hpp>
#include <str/xtos.hpp>

namespace {
typedef nsclient::core::storage_manager::storage_key storage_key;
typedef nsclient::core::storage_manager::storage_type storage_type;

storage_key mk_key(const std::string &plugin_name, const std::string &context, const std::string &key = "") { return storage_key(plugin_name, context, key); }
// Whether a stored key belongs to this owner and context. With the empty key
// sorting first, lower_bound(mk_key(owner, context)) is where they start.
bool in_context(const storage_key &k, const std::string &plugin_name, const std::string &context) {
  return std::get<0>(k) == plugin_name && std::get<1>(k) == context;
}
}  // namespace

const std::string nsclient::core::storage_manager::legacy_owner = "";

template <typename T>
bool read_chunk(::google::protobuf::io::CodedInputStream &stream, T &obj) {
  uint32_t size = 0;
  stream.ReadVarint32(&size);
  std::string tmp;
  stream.ReadString(&tmp, size);
  obj.ParseFromString(tmp);
  return true;
}
void nsclient::core::storage_manager::load() {
  // load() runs at boot before any plugin exists, so it does not overlap
  // put()/get(). save() no longer has that guarantee: a plugin can ask for one
  // from its own thread while requests are being served (the put `flush`
  // flag), which is exactly what the locking here and in save() is for.
  boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get write-mutex.");
    return;
  }

  std::string file = get_filename();

  std::ifstream in(file.c_str(), std::ios::in | std::ios::binary);

  typedef std::shared_ptr<google::protobuf::io::ZeroCopyInputStream> istr_type;
  typedef std::shared_ptr<google::protobuf::io::CodedInputStream> codedstr_type;
  istr_type raw_in = istr_type(new ::google::protobuf::io::IstreamInputStream(&in));
  codedstr_type coded_in = codedstr_type(new ::google::protobuf::io::CodedInputStream(raw_in.get()));

  ::PB::Storage::Storage::File header;
  if (!read_chunk(*coded_in, header)) {
    LOG_ERROR_CORE("Failed to read storage.");
    return;
  }
  // A file older than version 2 was written while every request resolved to
  // the plugin with id 0, so its owners are not the modules the entries
  // belong to. Hold them all under the legacy owner; each module claims its
  // own contexts on its first read (claim_legacy).
  const bool legacy = header.version() < file_version;
  for (long long i = 0; i < header.entries(); i++) {
    ::PB::Storage::Storage::Block block;
    if (!read_chunk(*coded_in, block)) {
      LOG_ERROR_CORE("Failed to read block " + str::xtos(i) + " from storage.");
      continue;
    }
    const std::string owner = legacy ? legacy_owner : block.owner();
    storage_[mk_key(owner, block.entry().context(), block.entry().key())] = storage_item(owner, block.entry());
  }
  // Loading a legacy file marks the store changed, so the next save writes
  // the new version even if no module has claimed anything yet.
  has_changed_ = legacy && header.entries() > 0;
}

bool nsclient::core::storage_manager::put(std::string plugin_name, const ::PB::Storage::Storage_Entry &entry) {
  boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get write-mutex.");
    return false;
  }
  storage_[mk_key(plugin_name, entry.context(), entry.key())] = storage_item(plugin_name, entry);
  has_changed_ = true;
  return true;
}

bool nsclient::core::storage_manager::try_get(const std::string &plugin_name, const std::string &context, entry_list &entries) {
  boost::shared_lock<boost::shared_mutex> readLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get read-mutex.");
    return false;
  }
  for (storage_type::const_iterator it = storage_.lower_bound(mk_key(plugin_name, context));
       it != storage_.end() && in_context(it->first, plugin_name, context); ++it) {
    entries.push_back(it->second.entry);
  }
  return true;
}

nsclient::core::storage_manager::entry_list nsclient::core::storage_manager::get(std::string plugin_name, std::string context) {
  entry_list ret;
  try_get(plugin_name, context, ret);
  return ret;
}

nsclient::core::storage_manager::entry_list nsclient::core::storage_manager::claim_legacy(const std::string &plugin_name, const std::string &context) {
  entry_list ret;
  if (plugin_name == legacy_owner) {
    return ret;
  }
  boost::unique_lock<boost::shared_mutex> writeLock(m_mutexRW, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    LOG_ERROR_CORE("FATAL ERROR: Could not get write-mutex.");
    return ret;
  }
  const storage_type::const_iterator own = storage_.lower_bound(mk_key(plugin_name, context));
  if (own != storage_.end() && in_context(own->first, plugin_name, context)) {
    return ret;
  }
  storage_type::iterator it = storage_.lower_bound(mk_key(legacy_owner, context));
  while (it != storage_.end() && in_context(it->first, legacy_owner, context)) {
    const ::PB::Storage::Storage_Entry entry = it->second.entry;
    it = storage_.erase(it);
    storage_[mk_key(plugin_name, entry.context(), entry.key())] = storage_item(plugin_name, entry);
    ret.push_back(entry);
  }
  if (!ret.empty()) {
    has_changed_ = true;
    LOG_INFO_CORE("Storage: moved " + str::xtos(ret.size()) + " entries of " + context + " from the shared pre-upgrade store to " + plugin_name);
  }
  return ret;
}

template <typename T>
bool write_chunk(::google::protobuf::io::CodedOutputStream &stream, const T &obj) {
  std::string tmp;
  obj.SerializeToString(&tmp);
  stream.WriteVarint32(static_cast<uint32_t>(tmp.size()));
  stream.WriteString(tmp);
  return true;
}

bool nsclient::core::storage_manager::save() {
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

std::string nsclient::core::storage_manager::get_filename() const { return path_->expand_path("${data-path}/nsclient.db"); }
std::string nsclient::core::storage_manager::get_tmp_name() const { return path_->expand_path("${data-path}/nsclient.tmp"); }
