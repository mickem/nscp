// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <RegexController.h>
#include <StreamResponse.h>

#include <nscapi/nscapi_core_wrapper.hpp>
#include <string>

#include "session_manager_interface.hpp"

// Fronts the Prometheus exporters the PrometheusExporters module knows of.
//
//   GET /api/v2/exporters                  the configured exporters (exporters.list)
//   GET /api/v2/exporters/<name>/metrics   one exporter's metrics    (exporters.get)
//
// The exporter listens on loopback and this is the only way in from the
// network, so what guards it is what guards the rest of the API: TLS, allowed
// hosts, the login and the grant. The controller fetches nothing itself. It
// asks the module, which owns the list of exporters and their URLs, and a
// caller can only name one of them - never a host, a port or a path.
class exporters_controller : public Mongoose::RegexpController {
  std::shared_ptr<session_manager_interface> session;
  const nscapi::core_wrapper *core;
  const unsigned int plugin_id;
  // The module instance asked: PrometheusExporters, or the alias one was
  // loaded under when `exporters module` names it.
  const std::string module;

 public:
  // `module` empty means the module under its own name.
  exporters_controller(const int version, const std::shared_ptr<session_manager_interface> &session, const nscapi::core_wrapper *core,
                       unsigned int plugin_id, const std::string &module = "");

  void get_exporters(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response);
  void get_metrics(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response);
};

namespace exporters_web {

// What the module's `scrape --with-headers` answers with:
//   Status: <code>\nContent-Type: <type>\n\n<body>
struct framed_reply {
  int status = 0;
  std::string content_type;
  std::string body;
};

// False when the text is not in that shape; a reply that cannot be read is
// never passed on as if it were metrics.
bool parse_framed(const std::string &text, framed_reply &reply);

// Letters, digits, `-` and `_`, at most 64 of them and not starting with a
// `-` or `_`: what the module accepts as an exporter's name. Checked here as
// well so that nothing else ever reaches the module as an argument.
bool valid_exporter_name(const std::string &name);

}  // namespace exporters_web
