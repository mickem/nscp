// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "self_updater.hpp"

#include <boost/chrono.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/filesystem.hpp>
#include <ctime>
#include <file_helpers.hpp>
#include <fstream>
#include <net/http/client.hpp>
#include <onboarding/sync.hpp>
#include <random>
#include <str/utils_no_boost.hpp>
#include <threads/guarded_thread.hpp>

namespace self_update {

namespace {

const char *const log_module = "update";
const char *const attempt_file = "last-attempt.json";

// Release metadata is a few hundred kilobytes for a long list of releases.
const std::size_t max_metadata_bytes = 5u * 1024u * 1024u;
// An installer of ours is tens of megabytes. Used only when the metadata does
// not give a size, to bound what a server can make us hold.
const std::size_t max_installer_bytes = 512u * 1024u * 1024u;
const int max_redirects = 5;

// While there is nothing to do yet: how often the window is looked at, and
// how soon a failed lookup is tried again.
const unsigned long idle_poll_seconds = 10 * 60;
const unsigned long retry_lookup_seconds = 60 * 60;
// Not at once at boot: a service that just came up, perhaps out of an install
// that went wrong, runs for a while before it is stopped for another.
const unsigned long startup_delay_seconds = 5 * 60;

http::response real_get(const config &cfg, const identity &who, const std::string &url, const std::size_t max_bytes) {
  const http::parsed_url parsed = http::parse_url(url);
  if (parsed.host.empty()) throw std::runtime_error("invalid url: " + url);
  http::proxy_config proxy = http::parse_proxy_url(cfg.proxy_url);
  for (const std::string &entry : str::utils::split_lst(cfg.no_proxy, ",")) {
    if (!entry.empty()) proxy.no_proxy.push_back(entry);
  }
  http::http_client_options options(parsed.protocol, cfg.tls_version, cfg.verify_mode, cfg.ca, proxy);
  options.timeout_seconds_ = cfg.timeout_seconds;
  options.max_response_bytes_ = max_bytes;
  http::request request("GET", parsed.host, parsed.path);
  // 1.1, not the client's default of 1.0: it is what the GitHub API and the
  // host that serves the files expect, and fetch_strict reads its framing
  // (Content-Length, chunked) properly.
  request.version_ = http::request::version::http_1_1;
  request.add_header("Accept", "application/vnd.github+json, */*;q=0.8");
  // The GitHub API refuses a request without one.
  request.add_header("User-Agent", "NSClient++/" + who.running + " (" + who.flavour + ") self-update");
  http::simple_client client(options);
  // Strict: a body cut short is an error here, not a shorter body.
  return client.fetch_strict(parsed.host, parsed.port, request);
}

bool is_redirect(const unsigned int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

// GET `url`, following redirects - a release file on GitHub is served from
// another host than the one that lists it. Every hop has to be a url we would
// have fetched in the first place, and https never leads to http.
bool fetch(const config &cfg, const identity &who, const seams &s, std::string url, const std::size_t max_bytes, http::response &out, std::string &error) {
  for (int hop = 0; hop <= max_redirects; ++hop) {
    if (!allowed_url(url, cfg.allow_plaintext, error)) return false;
    try {
      out = s.get ? s.get(url, max_bytes) : real_get(cfg, who, url, max_bytes);
    } catch (const std::exception &e) {
      error = "request to " + url + " failed: " + utf8::utf8_from_native(e.what());
      return false;
    }
    if (!is_redirect(out.status_code_)) return true;
    const auto location = out.headers_.find("location");
    const std::string next = location == out.headers_.end() ? std::string() : resolve_redirect(url, location->second);
    if (next.empty()) {
      error = "redirect from " + url + " leads nowhere usable";
      return false;
    }
    if (is_https(url) && !is_https(next)) {
      error = "refusing a redirect from https to " + next;
      return false;
    }
    url = next;
  }
  error = "too many redirects";
  return false;
}

// A file name of ours and nothing else: it is joined to the download folder.
bool safe_file_name(const std::string &name) {
  if (name.empty() || name.size() > 128 || name[0] == '.') return false;
  for (const char c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') return false;
  }
  return true;
}

std::string native(const boost::filesystem::path &path) {
  boost::filesystem::path copy(path);
  return copy.make_preferred().string();
}

unsigned long with_jitter_ms(const unsigned long seconds) {
  std::random_device rd;
  const unsigned long base = seconds * 1000UL;
  // Upwards only: a fleet of hosts started together does not ask together,
  // and nobody asks more often than the interval says.
  return base + rd() % (base / 10 + 1);
}

std::string format_time(const std::int64_t when) {
  try {
    return boost::posix_time::to_iso_extended_string(boost::posix_time::from_time_t(static_cast<std::time_t>(when))) + "Z";
  } catch (const std::exception &) {
    return str::xtos(when);
  }
}

}  // namespace

bool lookup(const config &cfg, const identity &who, const std::string &tag, release &out, std::string &error, const seams &s) {
  if (!tag.empty() && !valid_tag(tag)) {
    error = "not a release tag: " + tag;
    return false;
  }
  const std::string url = release_url(cfg.url, tag, cfg.experimental);
  http::response response;
  if (!fetch(cfg, who, s, url, max_metadata_bytes, response, error)) return false;
  if (response.status_code_ == 404 && !tag.empty()) {
    error = "there is no release " + tag;
    return false;
  }
  if (!response.is_2xx()) {
    error = "HTTP " + str::xtos(response.status_code_) + " from " + url;
    return false;
  }
  // A release asked for by name is taken as it is; only "the newest" is
  // filtered by channel.
  if (!parse_releases(response.payload_, cfg.experimental || !tag.empty(), out, error)) {
    error = url + ": " + error;
    return false;
  }
  if (!tag.empty() && out.tag != tag) {
    error = url + " answered with release " + out.tag + ", not " + tag;
    return false;
  }
  return true;
}

attempt read_attempt(const std::string &folder) {
  try {
    const boost::filesystem::path file = boost::filesystem::path(folder) / attempt_file;
    boost::system::error_code ec;
    if (!boost::filesystem::is_regular_file(file, ec)) return attempt();
    return attempt_from_json(file_helpers::read_file_as_string(file));
  } catch (const std::exception &) {
    return attempt();
  }
}

bool write_attempt(const std::string &folder, const attempt &a) {
  try {
    const boost::filesystem::path file = boost::filesystem::path(folder) / attempt_file;
    std::ofstream out(file.string().c_str(), std::ios::binary | std::ios::trunc);
    out << to_json(a);
    out.close();
    return !out.fail();
  } catch (const std::exception &) {
    return false;
  }
}

bool install(const config &cfg, const identity &who, const release &rel, const asset &installer, started &out, std::string &error, const seams &s) {
  if (!s.supported()) {
    error = "installing a release is only supported on Windows, for a copy installed by the MSI. On this platform, install " + rel.tag +
            " with the package manager";
    return false;
  }
  if (!s.installed_by_msi()) {
    error =
        "this copy of NSClient++ was not installed by the MSI, so there is nothing for the installer to upgrade. Update it the way it was "
        "installed (unpack the new zip, or use the package manager that put it here)";
    return false;
  }
  if (!s.elevated()) {
    error = "installing needs an elevated prompt (Run as administrator)";
    return false;
  }
  if (installer.sha256.empty()) {
    error = "release " + rel.tag + " publishes no SHA-256 for " + installer.name + ": refusing to install a file that cannot be checked";
    return false;
  }
  if (!safe_file_name(installer.name)) {
    error = "refusing the installer name '" + installer.name + "'";
    return false;
  }
  if (cfg.folder.empty()) {
    error = "no download folder is configured ([" + std::string(section) + "] folder)";
    return false;
  }
  if (!s.protect_folder(cfg.folder, error)) {
    error = "cannot secure the download folder " + cfg.folder + ": " + error;
    return false;
  }

  http::response response;
  const std::size_t limit = installer.size > 0 && installer.size < max_installer_bytes ? static_cast<std::size_t>(installer.size) : max_installer_bytes;
  if (!fetch(cfg, who, s, installer.url, limit, response, error)) return false;
  if (!response.is_2xx()) {
    error = "HTTP " + str::xtos(response.status_code_) + " from " + installer.url;
    return false;
  }
  if (installer.size > 0 && response.payload_.size() != installer.size) {
    error = installer.name + " is " + str::xtos(response.payload_.size()) + " bytes, the release says " + str::xtos(installer.size);
    return false;
  }
  std::string digest;
  try {
    digest = onboarding::sha256_hex(response.payload_);
  } catch (const std::exception &e) {
    error = std::string("cannot compute the SHA-256 of the download: ") + utf8::utf8_from_native(e.what());
    return false;
  }
  if (digest != installer.sha256) {
    error = installer.name + " does not match the published SHA-256 (got " + digest + ", the release says " + installer.sha256 + ")";
    return false;
  }

  const boost::filesystem::path folder(cfg.folder);
  const boost::filesystem::path file = folder / installer.name;
  const boost::filesystem::path log = folder / ("install-" + rel.number.to_string() + ".log");
  boost::system::error_code ec;
  try {
    std::ofstream stream(file.string().c_str(), std::ios::binary | std::ios::trunc);
    stream.write(response.payload_.data(), static_cast<std::streamsize>(response.payload_.size()));
    stream.close();
    if (stream.fail()) throw std::runtime_error("write failed");
  } catch (const std::exception &e) {
    boost::filesystem::remove(file, ec);
    error = "cannot write " + native(file) + ": " + utf8::utf8_from_native(e.what());
    return false;
  }
  // The copy in memory is no longer needed, and it is tens of megabytes.
  std::string().swap(response.payload_);

  out = started();
  out.file = native(file);
  out.log = native(log);
  if (cfg.require_signature) {
    if (!s.verify_publisher(out.file, out.publisher, error)) {
      boost::filesystem::remove(file, ec);
      error = installer.name + " failed the signature check: " + error;
      return false;
    }
  }

  // Written before the installer is started: once it runs, this process is
  // on its way out, and a record that is missing would let the background
  // updater start the same failing install again on every check.
  attempt record;
  record.from = who.running;
  record.target = rel.number.to_string();
  record.started = static_cast<std::int64_t>(std::time(nullptr));
  record.log = out.log;
  if (!write_attempt(cfg.folder, record)) {
    error = "cannot record the install in " + cfg.folder;
    return false;
  }
  if (!s.start_installer(installer_arguments(out.file, out.log), error)) {
    error = "cannot start the installer: " + error;
    return false;
  }
  return true;
}

outcome report_previous_attempt(const config &cfg, const identity &who, const nsclient::logging::log_client_accessor &logger) {
  attempt last = read_attempt(cfg.folder);
  const outcome result = assess(last, parse_version(who.running));
  if (result == outcome::none || last.reported) return result;
  if (result == outcome::succeeded) {
    logger->info(log_module, __FILE__, __LINE__, "NSClient++ was updated from " + last.from + " to " + last.target);
    // The installer has done its job; the log stays for whoever wants it.
    try {
      boost::system::error_code ec;
      for (boost::filesystem::directory_iterator it(cfg.folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".msi") boost::filesystem::remove(it->path(), ec);
      }
    } catch (const std::exception &) {
    }
  } else {
    logger->error(log_module, __FILE__, __LINE__,
                  "The update to " + last.target + " started " + format_time(last.started) + " did not install: still running " + who.running +
                      ". Installer log: " + last.log);
  }
  last.reported = true;
  write_attempt(cfg.folder, last);
  return result;
}

updater::updater(nsclient::logging::log_client_accessor logger, config cfg, identity who, seams s)
    : logger_(std::move(logger)), config_(std::move(cfg)), who_(std::move(who)), seams_(std::move(s)) {}

updater::~updater() {
  try {
    stop();
  } catch (...) {
  }
}

void updater::start() {
  if (thread_) return;
  thread_ = threads::start_guarded_thread("self update", [this] { this->thread_proc(); }, [this](const std::string &message) { error(message); });
}

void updater::stop() {
  if (thread_) {
    thread_->interrupt();
    thread_->join();
    thread_.reset();
  }
}

void updater::info(const std::string &message) const { logger_->info(log_module, __FILE__, __LINE__, message); }
void updater::error(const std::string &message) const { logger_->error(log_module, __FILE__, __LINE__, message); }

void updater::complain(const std::string &message) {
  if (message == last_complaint_) return;
  last_complaint_ = message;
  error(message);
}

updater::round updater::check(const int minute_of_day, const std::int64_t now) {
  // An installer that never got as far as stopping the service leaves the
  // same process running to find out.
  report_previous_attempt(config_, who_, logger_);
  if (!config_.when.contains(minute_of_day)) return round::outside_window;

  std::string problem;
  release rel;
  if (!lookup(config_, who_, "", rel, problem, seams_)) {
    complain("Automatic update: cannot look up the newest release: " + problem);
    return round::failed;
  }
  const version running = parse_version(who_.running);
  if (!decide(running, rel.number, false).install) {
    last_complaint_.clear();
    return round::done;
  }
  asset installer;
  if (!select_installer(rel, who_.flavour, installer, problem)) {
    complain("Automatic update: " + rel.tag + " is available, but " + problem);
    return round::failed;
  }
  const attempt last = read_attempt(config_.folder);
  if (held_back(last, running, rel.number, now, static_cast<std::int64_t>(config_.retry_interval))) {
    complain("Automatic update: " + rel.tag + " is available, but the install started " + format_time(last.started) +
             " did not take. Not trying it again before the retry interval has passed; installer log: " + last.log);
    return round::done;
  }
  started result;
  if (!install(config_, who_, rel, installer, result, problem, seams_)) {
    complain("Automatic update to " + rel.tag + " failed: " + problem);
    return round::failed;
  }
  last_complaint_.clear();
  info("Automatic update: installing NSClient++ " + rel.tag + " (running " + who_.running +
       "). The installer stops this service, replaces it and starts it again. Installer log: " + result.log);
  return round::done;
}

void updater::thread_proc() {
  try {
    boost::this_thread::sleep_for(boost::chrono::milliseconds(with_jitter_ms(startup_delay_seconds)));
    while (true) {
      const boost::posix_time::time_duration time_of_day = boost::posix_time::second_clock::local_time().time_of_day();
      const round result = check(static_cast<int>(time_of_day.hours() * 60 + time_of_day.minutes()), static_cast<std::int64_t>(std::time(nullptr)));
      unsigned long sleep = config_.check_interval;
      if (result == round::outside_window) sleep = (std::min)(sleep, idle_poll_seconds);
      if (result == round::failed) sleep = (std::min)(sleep, retry_lookup_seconds);
      boost::this_thread::sleep_for(boost::chrono::milliseconds(with_jitter_ms(sleep)));
    }
  } catch (const boost::thread_interrupted &) {
    // stop()
  }
}

}  // namespace self_update
