// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/thread.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <net/http/http_response.hpp>
#include <nsclient/logger/logger.hpp>
#include <string>
#include <vector>

#include "self_update.hpp"

// The half of the self update that touches the outside world: asking for a
// release, downloading and checking its installer, and handing that to the
// Windows Installer. The rules it applies are in self_update.hpp.
namespace self_update {

// What only the operating system can answer. Windows has the real ones
// (self_update_win.cpp); everywhere else there is no installer to hand a
// release to and they say so (self_update_unix.cpp).
namespace platform {
// Whether this platform can install a release at all.
bool supported();
// Whether this process may install software: an elevated administrator, or
// the service account.
bool elevated();
// Whether an MSI-installed NSClient++ is registered on this machine. A copy
// unpacked from the zip, or put there by Scoop, has no product for the
// installer to upgrade - it would install a second one beside it.
bool installed_by_msi();
// Create `folder` and restrict it to SYSTEM and Administrators. The installer
// is checked and then opened again by the Windows Installer; nobody else may
// be able to swap the file in between.
bool protect_folder(const std::string &folder, std::string &error);
// Check that `file` carries a valid Authenticode signature whose signer is
// the one that signed the running executable. `publisher` is who signed it.
bool verify_publisher(const std::string &file, std::string &publisher, std::string &error);
// Start msiexec with `arguments`, detached: it outlives this process, which
// is the point - the installer stops and replaces whoever started it.
bool start_installer(const std::vector<std::string> &arguments, std::string &error);
}  // namespace platform

// How a url is fetched. Replaceable so a unit test can answer a request with
// any status, redirect or body without a socket; the default is the real one.
// `max_bytes` bounds the body. Throws for a request that got no answer.
typedef std::function<http::response(const std::string &url, std::size_t max_bytes)> get_function;

struct seams {
  get_function get;
  std::function<bool()> supported = &platform::supported;
  std::function<bool()> elevated = &platform::elevated;
  std::function<bool()> installed_by_msi = &platform::installed_by_msi;
  std::function<bool(const std::string &, std::string &)> protect_folder = &platform::protect_folder;
  std::function<bool(const std::string &, std::string &, std::string &)> verify_publisher = &platform::verify_publisher;
  std::function<bool(const std::vector<std::string> &, std::string &)> start_installer = &platform::start_installer;
};

// Who is asking, for the User-Agent the GitHub API requires.
struct identity {
  std::string running;  // the running version, e.g. 0.28.0
  std::string flavour;  // the build, e.g. x64 or Win32-legacy-xp
};

// Ask for a release: `tag`, or the newest when it is empty.
bool lookup(const config &cfg, const identity &who, const std::string &tag, release &out, std::string &error, const seams &s = seams());

// What install() did, for whoever reports it.
struct started {
  std::string file;       // the staged installer
  std::string log;        // where msiexec writes its log
  std::string publisher;  // who signed it; empty when the signature was not required
};

// Download the installer, check it, and start it. Every check comes before
// the installer is started and any one of them failing stops there:
//   - this platform installs releases, and this process may install software
//   - an MSI-installed copy is there to upgrade
//   - the release publishes a SHA-256 for the file, and the download matches
//   - the file is signed by the publisher of the running executable
// On success the installer is running and will stop this service.
bool install(const config &cfg, const identity &who, const release &rel, const asset &installer, started &out, std::string &error, const seams &s = seams());

// The record of the last installer that was started, kept in the download
// folder. An unreadable or missing record is no attempt.
attempt read_attempt(const std::string &folder);
bool write_attempt(const std::string &folder, const attempt &a);

// Say once, in the log, how the last install went - the process that started
// it is gone by the time the answer exists. Returns what it found.
outcome report_previous_attempt(const config &cfg, const identity &who, const nsclient::logging::log_client_accessor &logger);

// The background updater: started by the core when [/settings/update]
// automatic is on. Asks for the newest release every `check interval`, and
// inside the maintenance window installs one that is newer than what runs.
class updater {
 public:
  updater(nsclient::logging::log_client_accessor logger, config cfg, identity who, seams s = seams());
  ~updater();
  // Start the thread. Separate from the constructor so a unit test can step
  // check() by hand instead.
  void start();
  void stop();

  enum class round {
    done,            // asked, and either nothing to do or the installer is running
    outside_window,  // not now: nothing was asked
    failed,          // could not ask, or could not install what was found
  };
  // One round: look up, decide, install. `minute_of_day` and `now` are the
  // clock, passed in so a test can set them.
  round check(int minute_of_day, std::int64_t now);

 private:
  void thread_proc();
  void info(const std::string &message) const;
  void error(const std::string &message) const;
  // Log a reason nothing was installed, unless it is the one logged last.
  void complain(const std::string &message);

  nsclient::logging::log_client_accessor logger_;
  config config_;
  identity who_;
  seams seams_;
  std::shared_ptr<boost::thread> thread_;
  // The last thing reported as the reason nothing was installed, so a
  // standing condition is logged once and not on every check.
  std::string last_complaint_;
};

}  // namespace self_update
