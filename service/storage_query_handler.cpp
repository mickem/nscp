// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_query_handler.hpp"

#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_exec.hpp>

#include <str/xtos.hpp>
#include <vector>

#include "plugins/dll_plugin.h"

namespace nsclient {

namespace core {

storage_query_handler::storage_query_handler(nsclient::core::storage_manager_instance storage_, nsclient::core::plugin_mgr_instance plugins_,
                                             nsclient::logging::logger_instance logger_, const PB::Storage::StorageRequestMessage &request)
    : storage_(storage_), plugins_(plugins_), logger_(logger_), request_(request) {}

void storage_query_handler::parse(PB::Storage::StorageResponseMessage &response) {
  // One request is one transaction: either every put in it is stored, or none
  // is and every one of them says so. With the file store the transaction is
  // a no-op, and each put stands on its own as it always has.
  //
  // The owners are resolved first, outside it: resolving takes the plugin
  // list's lock, and a module being loaded under that lock may be asking the
  // store for its state at the same time.
  std::vector<storage_owner> owners;
  owners.reserve(static_cast<std::size_t>(request_.payload_size()));
  for (const PB::Storage::StorageRequestMessage::Request &r : request_.payload()) {
    owners.push_back(resolve_owner(r.plugin_id()));
  }
  storage_manager::transaction transaction(*storage_);
  std::size_t next = 0;
  std::vector<int> puts;       // payload index of every put
  std::vector<int> flushes;    // ...and of the stored ones asking for a flush
  bool failed = false;
  for (const PB::Storage::StorageRequestMessage::Request &r : request_.payload()) {
    const storage_owner &owner = owners[next++];
    // plugin_id, not id: id is a request correlation number nobody sets, and
    // reading it resolved every request to the plugin with id 0 - so every
    // module shared one owner and could overwrite another's entries.
    if (r.has_get()) {
      parse_get(owner, r.plugin_id(), r.get(), response);
    } else if (r.has_put()) {
      const int index = response.payload_size();
      puts.push_back(index);
      if (!parse_put(owner, r.plugin_id(), r.put(), response)) {
        failed = true;
      } else if (r.put().flush()) {
        flushes.push_back(index);
      }
    } else {
      LOG_ERROR_CORE("Storage query: Unsupported action");
    }
  }
  if (!transaction.active()) {
    // No transaction could be had: each put was taken (or refused) on its
    // own, and its answer already says which.
  } else if (failed || !transaction.commit()) {
    transaction.rollback();
    if (storage_->is_transactional()) {
      // Nothing of this request was kept, so no put in it may say otherwise:
      // a module would never write again what it was told is stored.
      for (const int index : puts) {
        PB::Storage::StorageResponseMessage::Response *payload = response.mutable_payload(index);
        if (payload->result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) continue;
        payload->mutable_put()->set_error("Rolled back");
        payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
        payload->mutable_result()->set_message(payload->put().context() + " was not stored: " +
                                               (failed ? "another entry in the same request could not be" : "the request could not be committed"));
      }
      return;
    }
  }
  // A plugin asking for a flush wants this entry on disk now rather than at
  // the next shutdown (file store) or the next checkpoint (SQLite), because
  // a kill or a power loss in between would lose it. Done once the request is
  // committed: a checkpoint only writes what is. A flush that did not reach
  // the disk fails the put: the entry is stored and a later save may still
  // write it, but "it is on disk" is what was asked for and what an OK would
  // be read as.
  if (!flushes.empty() && !storage_->save()) {
    for (const int index : flushes) {
      PB::Storage::StorageResponseMessage::Response *payload = response.mutable_payload(index);
      payload->mutable_put()->set_error("Not written to disk");
      payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
      payload->mutable_result()->set_message(payload->put().context() + " is stored but could not be written to disk");
    }
  }
}

storage_owner storage_query_handler::resolve_owner(const long long plugin_id) {
  if (plugin_id < 0) {
    return storage_owner();
  }
  nsclient::core::plugin_manager::plugin_type plugin = plugins_->find_plugin(static_cast<unsigned int>(plugin_id));
  if (!plugin) {
    return storage_owner();
  }
  // Both halves, not get_alias_or_name(): the file store keys by that one
  // string (storage_owner::name()), the SQLite store keeps them apart.
  return storage_owner(plugin->getModule(), plugin->get_alias());
}

void storage_query_handler::parse_get(const storage_owner &owner, const long long plugin_id, const PB::Storage::StorageRequestMessage::Request::Get &q,
                                      PB::Storage::StorageResponseMessage &response) {
  PB::Storage::StorageResponseMessage::Response *payload = response.add_payload();
  if (owner.name().empty()) {
    // An unresolved caller would otherwise read the legacy entries every
    // module is about to claim (owner "" is where they are held).
    LOG_ERROR_CORE("Storage query: unknown plugin id " + str::xtos(plugin_id) + " reading " + q.context());
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    payload->mutable_result()->set_message("Unknown plugin id: " + str::xtos(plugin_id));
    return;
  }
  storage_manager::entry_list entries;
  if (!storage_->try_get(owner, q.context(), entries, q.key())) {
    // Not an empty answer: the caller would take that for "nothing stored".
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    payload->mutable_result()->set_message("The store is busy: " + q.context() + " was not read");
    return;
  }
  if (entries.empty() && !q.own_only()) {
    // Nothing of its own yet: take over what an older agent stored for this
    // context before entries were kept per module. Not for a caller that
    // asked for its own entries only (see own_only in storage.proto).
    entries = storage_->claim_legacy(owner, q.context());
  }
  for (const ::PB::Storage::Storage_Entry &e : entries) {
    // What was claimed is the whole context; the answer is still one key.
    if (!q.key().empty() && e.key() != q.key()) continue;
    payload->mutable_get()->add_entry()->CopyFrom(e);
  }
}
bool storage_query_handler::parse_put(const storage_owner &owner, const long long plugin_id, const PB::Storage::StorageRequestMessage::Request::Put &q,
                                      PB::Storage::StorageResponseMessage &response) {
  if (owner.name().empty()) {
    LOG_ERROR_CORE("Storage query: unknown plugin id " + str::xtos(plugin_id) + " writing " + q.entry().context());
    PB::Storage::StorageResponseMessage::Response *payload = response.add_payload();
    payload->mutable_put()->set_context(q.entry().context());
    payload->mutable_put()->set_key(q.entry().key());
    payload->mutable_put()->set_error("Unknown plugin id");
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    payload->mutable_result()->set_message("Unknown plugin id: " + str::xtos(plugin_id));
    return false;
  }
  // Every put is answered, with what became of it: a put that got no answer
  // read as a success to the module that sent it, whatever had happened.
  PB::Storage::StorageResponseMessage::Response *payload = response.add_payload();
  payload->mutable_put()->set_context(q.entry().context());
  payload->mutable_put()->set_key(q.entry().key());
  if (!storage_->put(owner, q.entry())) {
    payload->mutable_put()->set_error("The store is busy");
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    payload->mutable_result()->set_message("The store is busy: " + q.entry().context() + " was not stored");
    return false;
  }
  // The flush, when asked for, is parse()'s: it comes once the request is
  // committed.
  payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
  return true;
}

plugin_cache_item storage_query_handler::inventory_plugin_on_disk(nsclient::core::plugin_cache::plugin_cache_list_type &list, std::string plugin) {
  plugin_cache_item itm;
  try {
    bool loaded = false;
    plugin_type instance = plugins_->probe_module(plugin, loaded);
    if (!loaded) {
      return itm;
    }
    itm.dll = instance->getModule();
    itm.alias = "";
    itm.desc = instance->getDescription();
    itm.id = instance->get_id();
    itm.is_loaded = false;
    list.push_back(itm);
  } catch (const std::exception &e) {
    LOG_ERROR_CORE("Failed to load " + plugin + ": " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR_CORE("Failed to load " + plugin + ": UNKNOWN EXCEPTION");
  }
  return itm;
}

}  // namespace core
}  // namespace nsclient
