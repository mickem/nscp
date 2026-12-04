// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <nscapi/protobuf/command.hpp>
#include <string>
#include <vector>

#include "helper_protocol.hpp"
#include "screen_region.hpp"
#include "screen_state.hpp"

// check_screen and check_window, and the plumbing the `nscp screen` command
// line shares with them. Platform-neutral: the one thing that needs Windows,
// starting the capture helper in the console session, comes in as a
// function (screen_source_win.cpp in the module, a fake in the unit test).
namespace check_screen {

// One [/settings/screen/regions/<name>] object, parsed and validated.
struct region_config {
  std::string name;
  int monitor = 0;
  rect_pct area;
  std::string mask_text;
  cell_mask mask;
  // Non-empty when the settings could not be used; every check naming the
  // region then reports it instead of capturing.
  std::string error;

  // How a learned reference remembers the area it was learned for.
  std::string area_key() const { return to_string(area); }
  // What restarts the region's change history when it changes.
  std::string geometry() const;
};

// Build a region from its raw settings. Never throws; a bad value lands in
// `error`.
region_config make_region(const std::string &name, int monitor, const std::string &area, const std::string &mask);

// The outcome of trying to run the capture helper.
struct helper_run {
  enum status_type { ok, no_session, failed };
  status_type status = failed;
  std::string message;  // no_session/failed: why
  std::string output;   // ok: what the helper wrote
};
typedef std::function<helper_run(const std::vector<std::string> &args)> helper_runner;

struct screen_context {
  std::vector<region_config> regions;
  helper_runner run;
  std::string references_path;
  change_tracker *history = nullptr;  // optional
  std::function<long long()> now;     // seconds; defaults to time(nullptr)
};

// The message checks give when there is nobody at the console to look at.
extern const char *const kNoSession;

// Run the helper and parse what it wrote. On false, `run` says why:
// no_session (nobody logged in, or the console is locked) or failed.
bool capture(const screen_context &ctx, const protocol::capture_request &request, protocol::helper_output &out, helper_run &run);

// The values check_screen reports for one region.
struct region_values {
  std::string region;
  int monitor = 0;
  long long width = 0;
  long long height = 0;
  bool has_reference = false;
  long long similarity = 0;  // 0 without a reference
  long long brightness = 0;
  long long uniformity = 0;
  std::string dominant_color;
  long long unchanged_for = 0;
};
region_values measure(const region_config &region, const protocol::region_result &captured, const reference_store &refs, change_tracker *history,
                      long long now);

void check_screen(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                  const screen_context &ctx);
void check_window(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                  const screen_context &ctx);

// `nscp screen ...`: --show, --learn <region>, --learn-all, --forget
// <region>, --snapshot <file> [--region <name> | --monitor <n>]. Returns a
// process exit status (0 on success) and the text to print.
int command_line(const screen_context &ctx, const std::vector<std::string> &args, std::string &result);

}  // namespace check_screen
