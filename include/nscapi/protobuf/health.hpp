// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <nscapi/dll_defines_protobuf.hpp>

#ifdef WIN32
#pragma warning(push)
#pragma warning(disable : 4018)
#pragma warning(disable : 4100)
#pragma warning(disable : 4913)
#pragma warning(disable : 4512)
#pragma warning(disable : 4244)
#pragma warning(disable : 4127)
#pragma warning(disable : 4251)
#pragma warning(disable : 4275)
#pragma warning(disable : 4996)
#include <protobuf/health.pb.h>
#pragma warning(pop)
#else
#include <protobuf/health.pb.h>
#endif

#include <nscapi/protobuf/command.hpp>
#include <string>

// System health (PB::Health): the current state of every check the agent sees
// and the worst of them. Header-only and protobuf-only, because both sides
// need it: the core answers NSAPIHealthQuery with it, and a consumer - the REST
// controller, a module - parses what it gets back. The store itself is
// service/check_state_store.hpp.
namespace nscapi {
namespace health {

// The metadata keys a module puts in a request header to say what the core
// cannot see for itself. Like `nscp.caller_plugin_id` they are only
// trustworthy because no endpoint passes on a header from the wire.
//
//   check_name  on a query or a submission: the result belongs to the check
//               with this name (a schedule's alias), however deeply nested
//               the query is.
//   counted     on a submission: the core has already seen this result, as
//               the answer to a query that carried check_name.
//   nested      on a query: it is part of another check, which the core
//               cannot tell when the query comes from a new thread
//               (check_timeout).
constexpr const char *const check_name_key = "nscp.check_name";
constexpr const char *const counted_key = "nscp.check_counted";
constexpr const char *const nested_key = "nscp.check_nested";

// Say on a serialised submission which check it is the result of, and whether
// the core has already counted that result. Appended rather than parsed back
// and rebuilt: two serialised messages after each other read as one, with the
// header's metadata of both.
inline void name_submission(std::string &request, const std::string &name, const bool counted) {
  PB::Commands::SubmitRequestMessage extra;
  const auto add = [&extra](const char *key, const std::string &value) {
    PB::Common::KeyValue *kv = extra.mutable_header()->add_metadata();
    kv->set_key(key);
    kv->set_value(value);
  };
  add(check_name_key, name);
  if (counted) add(counted_key, "1");
  request += extra.SerializeAsString();
}

// A request, serialised, ready for NSAPIHealthQuery.
inline std::string make_request(const bool include_ok = false) {
  PB::Health::HealthRequestMessage message;
  message.add_payload()->set_include_ok(include_ok);
  return message.SerializeAsString();
}

}  // namespace health
}  // namespace nscapi
