// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_admin.hpp"

#include <algorithm>

#include "storage_backend.hpp"

namespace nsclient {
namespace core {

bool storage_selection::matches_owner(const std::string &owner_plugin, const std::string &owner_alias, const bool by_name) const {
  if (!by_name) {
    if (plugin && plugin.value() != owner_plugin) return false;
    if (alias && alias.value() != owner_alias) return false;
    return true;
  }
  // Known by name only: the owner is reported as ("", name).
  if (!plugin && !alias) return true;
  if (alias && !alias.value().empty()) return owner_alias == alias.value();
  if (plugin && !plugin.value().empty()) return owner_alias == plugin.value();
  // --plugin "" alone (--unresolved): every owner of such a store is known by
  // its name only.
  if (plugin && !alias) return true;
  // The legacy owner, ("", "").
  return owner_alias.empty();
}

bool storage_selection::matches(const std::string &owner_plugin, const std::string &owner_alias, const std::string &entry_context, const std::string &entry_key,
                                const bool by_name) const {
  if (!matches_owner(owner_plugin, owner_alias, by_name)) return false;
  if (context && context.value() != entry_context) return false;
  if (key && key.value() != entry_key) return false;
  return true;
}

std::int64_t storage_expires_at(const PB::Storage::Storage_Entry &entry) {
  if (entry.lifetime() != PB::Storage::Storage_Entry::TRANSIENT) return 0;
  const std::int64_t ttl = entry.ttl_seconds() > 0 ? entry.ttl_seconds() : storage_backend::default_ttl_seconds;
  return (std::max)(entry.last_written(), entry.last_read()) + ttl;
}

std::string describe_owner(const std::string &plugin, const std::string &alias, const bool by_name) {
  if (by_name) return alias.empty() ? std::string("(pre-upgrade entries no module has claimed yet)") : alias;
  if (plugin.empty() && alias.empty()) return "(pre-upgrade entries no module has claimed yet)";
  if (plugin.empty()) return alias + " (imported, no module has adopted it yet)";
  if (alias.empty()) return plugin;
  return plugin + " (alias " + alias + ")";
}

}  // namespace core
}  // namespace nsclient
