// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <RegexController.h>
#include <StreamResponse.h>

#include <memory>
#include <nscapi/nscapi_core_wrapper.hpp>

#include "session_manager_interface.hpp"

// REST view over the core's system health (service/check_state_store.hpp,
// reached through NSAPIHealthQuery):
//
//   GET /api/v2/health           the overall status and the failing checks   health.get
//   GET /api/v2/health?all=true  the same with every check
//
// The answer is a 200 whatever the status is: the status is the content. Not
// for a load balancer's probe, which has no session anyway.
class health_controller : public Mongoose::RegexpController {
  std::shared_ptr<session_manager_interface> session;
  const nscapi::core_wrapper *core;
  const unsigned int plugin_id;

 public:
  health_controller(int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core, unsigned int plugin_id);

  void get_health(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response);
};
