// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <nscapi/protobuf/storage.hpp>
#include <nsclient/logger/logger.hpp>

#include "plugins/plugin_manager.hpp"
#include "storage_manager.hpp"

namespace nsclient {

namespace core {

class storage_query_handler {
  storage_manager_instance storage_;
  plugin_mgr_instance plugins_;
  logging::logger_instance logger_;
  const PB::Storage::StorageRequestMessage &request_;

 public:
  storage_query_handler(storage_manager_instance storage_, plugin_mgr_instance plugins_, logging::logger_instance logger_,
                        const PB::Storage::StorageRequestMessage &request);

  void parse(PB::Storage::StorageResponseMessage &response);

  // `owner` is resolve_owner(plugin_id); plugin_id is for the messages.
  void parse_get(const storage_owner &owner, const long long plugin_id, const PB::Storage::StorageRequestMessage::Request::Get &q, PB::Storage::StorageResponseMessage &response);
  // True when the entry was stored. A flush it asks for is left to parse().
  bool parse_put(const storage_owner &owner, const long long plugin_id, const PB::Storage::StorageRequestMessage::Request::Put &q, PB::Storage::StorageResponseMessage &response);

 private:
  // The module a request is stored under: its module name and the alias it
  // was loaded with. name() is empty when the id names no loaded plugin.
  storage_owner resolve_owner(long long plugin_id);
  logging::logger_instance get_logger() const { return logger_; }
  void add_module(PB::Storage::StorageResponseMessage::Response *rp, const plugin_cache_item &plugin);
  plugin_cache_item inventory_plugin_on_disk(plugin_cache::plugin_cache_list_type &list, std::string plugin);
};

}  // namespace core
}  // namespace nsclient
