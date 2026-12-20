// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <list>
#include <nscapi/protobuf/storage.hpp>
#include <string>
#include <utility>

namespace nsclient {
namespace core {

// Who an entry belongs to: the module that stored it, and the alias that
// module was loaded with ("" when it was loaded without one).
//
// The store has always told owners apart by one string, the alias when there
// is one and the module name otherwise (name() below); the file store still
// does exactly that. The SQLite store keeps the two parts apart, so a later
// change can rename an alias or list a module's instances without guessing
// which of the two a stored string was.
//
// Constructible from a single string for the callers (and tests) that only
// ever had one: the string is taken as the module name, with no alias, which
// has the same name() as before.
struct storage_owner {
  std::string module;
  std::string alias;

  storage_owner() = default;
  storage_owner(std::string module_, std::string alias_) : module(std::move(module_)), alias(std::move(alias_)) {}
  // NOLINTNEXTLINE(google-explicit-constructor): a plain name is an owner.
  storage_owner(std::string name) : module(std::move(name)) {}
  // NOLINTNEXTLINE(google-explicit-constructor)
  storage_owner(const char *name) : module(name) {}

  // The single string the store has always keyed owners by.
  std::string name() const { return alias.empty() ? module : alias; }
};

// Where storage_manager keeps the entries. Two implementations: the file the
// core has always written (storage_file_backend, every build), and SQLite
// (storage_sqlite_backend, builds with NSCP_HAVE_SQLITE). Which one a build
// uses is decided at compile time by storage_manager.
//
// Every method is called by storage_manager, which catches whatever escapes;
// a backend reports a failure by returning false (or an empty list) and
// logging why, the way the store always has when its lock could not be had.
class storage_backend {
 public:
  typedef std::list<PB::Storage::Storage_Entry> entry_list;

  // The name entries of a file written before storage was keyed by owning
  // module (file version < 2) are held under until a module claims them
  // (claim_legacy): "". Before that fix every request was resolved to
  // whichever plugin happened to have id 0, so the owner written in such a
  // file says nothing about which module the entry really belongs to.
  static const std::string legacy_owner;

  virtual ~storage_backend() = default;

  // Read (or open) the store. Called once at boot; a backend that needs it is
  // also expected to open itself on first use if it never was.
  virtual void load() = 0;
  virtual bool put(const storage_owner &owner, const PB::Storage::Storage_Entry &entry) = 0;
  virtual bool try_get(const storage_owner &owner, const std::string &context, entry_list &entries) = 0;
  virtual entry_list claim_legacy(const storage_owner &owner, const std::string &context) = 0;
  // Make what has been put durable now.
  virtual bool save() = 0;
  // Release what the store holds open. A later call opens it again.
  virtual void close() = 0;

  // One storage request is one transaction (storage_query_handler). begin()
  // returns false when no transaction could be started (nothing then has to
  // be ended). While one is open, the thread that began it is the only one
  // using the store.
  virtual bool begin() = 0;
  virtual bool commit() = 0;
  virtual void rollback() = 0;
  // Whether rollback() undoes the puts made since begin(). The file store's
  // transaction is a no-op: what it took stays taken.
  virtual bool is_transactional() const = 0;
};

}  // namespace core
}  // namespace nsclient
