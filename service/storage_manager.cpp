// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_manager.hpp"

#include <str/utf8.hpp>
#include <utility>

#include "storage_file_backend.hpp"
#ifdef NSCP_HAVE_SQLITE
#include "storage_sqlite_backend.hpp"
#endif

const std::string nsclient::core::storage_manager::legacy_owner = "";

namespace {
std::unique_ptr<nsclient::core::storage_backend> make_backend(const nsclient::core::path_instance &path, const nsclient::logging::logger_instance &logger) {
#ifdef NSCP_HAVE_SQLITE
  return std::unique_ptr<nsclient::core::storage_backend>(new nsclient::core::storage_sqlite_backend(path, logger));
#else
  return std::unique_ptr<nsclient::core::storage_backend>(new nsclient::core::storage_file_backend(path, logger));
#endif
}
}  // namespace

// Called from plugin threads: whatever a backend lets escape is logged here
// and answered as a failure, never passed on.
#define STORAGE_GUARD(operation, failure)                                                                  \
  catch (const std::exception &e) {                                                                         \
    LOG_ERROR_CORE(std::string("Storage: ") + operation + " failed: " + utf8::utf8_from_native(e.what())); \
    failure;                                                                                                \
  }                                                                                                         \
  catch (...) {                                                                                             \
    LOG_ERROR_CORE(std::string("Storage: ") + operation + " failed: UNKNOWN EXCEPTION");                   \
    failure;                                                                                                \
  }

nsclient::core::storage_manager::storage_manager(const path_instance &path, const logging::logger_instance &logger)
    : logger_(logger), backend_(make_backend(path, logger)) {}

nsclient::core::storage_manager::storage_manager(const logging::logger_instance &logger, std::unique_ptr<storage_backend> backend)
    : logger_(logger), backend_(std::move(backend)) {}

nsclient::core::storage_manager::~storage_manager() {
  try {
    backend_.reset();
  } catch (...) {
  }
}

void nsclient::core::storage_manager::load() {
  try {
    backend_->load();
  }
  STORAGE_GUARD("load", return)
}

bool nsclient::core::storage_manager::put(const storage_owner &owner, const ::PB::Storage::Storage_Entry &entry) {
  try {
    return backend_->put(owner, entry);
  }
  STORAGE_GUARD("put", return false)
}

bool nsclient::core::storage_manager::try_get(const storage_owner &owner, const std::string &context, entry_list &entries, const std::string &key) {
  try {
    return backend_->try_get(owner, context, key, entries);
  }
  STORAGE_GUARD("get", return false)
}

nsclient::core::storage_manager::entry_list nsclient::core::storage_manager::get(const storage_owner &owner, const std::string &context) {
  entry_list ret;
  try_get(owner, context, ret);
  return ret;
}

nsclient::core::storage_manager::entry_list nsclient::core::storage_manager::claim_legacy(const storage_owner &owner, const std::string &context) {
  try {
    return backend_->claim_legacy(owner, context);
  }
  STORAGE_GUARD("claim", return entry_list())
}

bool nsclient::core::storage_manager::save() {
  try {
    return backend_->save();
  }
  STORAGE_GUARD("save", return false)
}

void nsclient::core::storage_manager::close() {
  try {
    backend_->close();
  }
  STORAGE_GUARD("close", return)
}

bool nsclient::core::storage_manager::is_transactional() const { return backend_->is_transactional(); }

nsclient::core::storage_manager::transaction::transaction(storage_manager &store) : store_(store), active_(false) {
  try {
    active_ = store_.backend_->begin();
  }
  STORAGE_GUARD("begin", active_ = false)
}

nsclient::core::storage_manager::transaction::~transaction() {
  if (active_) rollback();
}

bool nsclient::core::storage_manager::transaction::commit() {
  if (!active_) return false;
  active_ = false;
  try {
    return store_.backend_->commit();
  }
  STORAGE_GUARD("commit", return false)
}

void nsclient::core::storage_manager::transaction::rollback() {
  if (!active_) return;
  active_ = false;
  try {
    store_.backend_->rollback();
  }
  STORAGE_GUARD("rollback", return)
}
