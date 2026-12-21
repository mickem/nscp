// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_file_backend.hpp"

#include <boost/filesystem.hpp>
#include <boost/thread/locks.hpp>
#include <file_helpers.hpp>
#include <fstream>
#include <memory>
#include <nscapi/protobuf/io.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <utility>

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
    : path_(std::move(path)), logger_(std::move(logger)), file_(std::move(file)), tmp_file_(std::move(tmp_file)), has_changed_(false) {}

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

std::string nsclient::core::storage_file_backend::get_filename() const { return path_->expand_path(file_); }
std::string nsclient::core::storage_file_backend::get_tmp_name() const { return path_->expand_path(tmp_file_); }
