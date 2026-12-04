// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>
#include <vector>

#include "screen_region.hpp"
#include "screen_signature.hpp"

// What crosses between the agent and the capture helper.
//
// The agent runs in session 0 and cannot see a desktop, so it starts the
// helper (nscp-screen-helper.exe) inside the console session. The request
// travels as the helper's command line, the answer as its standard output:
// one record per line, fields separated by tabs, every field escaped. Only
// numbers, signatures and window metadata come back - never pixels.
//
// The helper runs as whoever is logged in at the console, so its output is
// untrusted input to the agent: parse_output() checks the header, the
// trailer, every count, length and range, and refuses anything else rather
// than guessing. Platform-neutral so both ends and the unit test share it.
namespace check_screen {
namespace protocol {

constexpr const char *kMagic = "NSCP-SCREEN";
constexpr int kVersion = 1;

// Bounds on what parse_output accepts.
constexpr std::size_t kMaxOutputBytes = 4 * 1024 * 1024;
// Above a signature's 6144 hex digits; window titles are cut far below it.
constexpr std::size_t kMaxField = 8192;
constexpr std::size_t kMaxMonitors = 32;
constexpr std::size_t kMaxRegions = 256;
constexpr std::size_t kMaxWindows = 4096;

struct region_request {
  std::string name;
  int monitor = 0;
  rect_pct area;
};

// `capture`: list the windows and/or reduce each region to a signature.
struct capture_request {
  bool windows = false;
  std::vector<region_request> regions;
};

// `snapshot`: write one real image to a local file (BMP). The whole monitor,
// or one area of it. Only ever run from the local command line.
struct snapshot_request {
  std::string path;
  int monitor = 0;
  bool has_area = false;
  rect_pct area;
};

std::vector<std::string> build_capture_args(const capture_request &request);
std::vector<std::string> build_snapshot_args(const snapshot_request &request);

// Helper side. `args` excludes the program name. Exactly one of the two
// requests is filled; `is_snapshot` says which.
bool parse_args(const std::vector<std::string> &args, capture_request &capture, snapshot_request &snapshot, bool &is_snapshot, std::string &error);

struct monitor_info {
  int index = 0;
  pixel_rect rect;
  bool primary = false;
};

struct region_result {
  std::string name;
  bool ok = false;
  std::string error;  // when !ok
  long width = 0;     // captured size in pixels
  long height = 0;
  signature sig;
};

struct window_info {
  std::string title;
  std::string process;  // executable file name, empty when it could not be read
  std::string window_class;
  unsigned long pid = 0;
  bool foreground = false;
  bool dialog = false;
  bool hung = false;
  bool topmost = false;
  bool fullscreen = false;
  int monitor = -1;  // index as in monitor_info, -1 when not on any
};

struct helper_output {
  unsigned long session = 0;
  // The input desktop's name: "Default" while the user's desktop is shown,
  // "Winlogon" on the lock screen, empty when it could not be read.
  std::string desktop;
  std::string snapshot;  // snapshot: the file written
  std::vector<monitor_info> monitors;
  std::vector<region_result> regions;
  std::vector<window_info> windows;
};

// Helper side: the full answer, header to trailer.
std::string render_output(const helper_output &out);
// Helper side: a failure that stops the helper (written instead of a normal
// answer, and still a complete, parseable one).
std::string render_failure(const std::string &message);

// Agent side. False with `error` set for anything that is not a complete,
// well-formed answer - including a failure the helper reported.
bool parse_output(const std::string &text, helper_output &out, std::string &error);

// Field escaping: backslash, tab, CR and LF become \\ \t \r \n; any other
// control character is dropped. unescape() refuses an unknown escape.
std::string escape(const std::string &field);
bool unescape(const std::string &field, std::string &out);

}  // namespace protocol
}  // namespace check_screen
