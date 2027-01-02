// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "update_cli.hpp"

#include <boost/algorithm/string/predicate.hpp>
#include <boost/filesystem.hpp>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <list>
#include <net/http/client.hpp>
#include <onboarding/sync.hpp>
#include <sstream>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <update/update.hpp>

#ifdef WIN32
// windows.h first: the headers after it need its types.
// clang-format off
#include <windows.h>
#include <msi.h>
#include <sddl.h>
#include <shlobj.h>
#include <winhttp.h>
// clang-format on

#include "windows_ca_store.hpp"
#else
#include <sys/stat.h>
#include <unistd.h>

#include <process/exec_command.hpp>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace fs = boost::filesystem;

namespace {

const int max_redirects = 5;
// The release listing and the manifest are small; a package is bounded by the
// size its manifest entry states instead.
const std::size_t max_document_bytes = 8u * 1024u * 1024u;
#ifndef WIN32
// A package manager resolving dependencies over a slow mirror takes a while,
// and ending it part way through a transaction leaves a half-configured
// package, so this is generous: it only stops an installer that hangs.
const int install_timeout_ms = 2 * 60 * 60 * 1000;
#endif

struct update_error : std::runtime_error {
  explicit update_error(const std::string &what) : std::runtime_error(what) {}
};

std::string user_agent(const std::string &running_version) { return "NSClient++/" + running_version + " nscp-update"; }

#ifdef WIN32
// Windows keeps only some root certificates on disk and fetches the rest the
// first time something needs them, so on a fresh server the bundle exported
// from its store (${ca-path}) may not hold the root the release server's
// certificate chains to. Asking Windows itself to connect makes it fetch that
// root; the bundle is then exported again. Best effort: false when nothing
// could be refreshed, and the caller reports the original failure.
//
// `bundle` is replaced where this account may write it. Where it may not -
// an ordinary user running --check - the fresh copy goes to `fallback`
// instead, and `used` says which file now holds it.
bool refresh_windows_trust(const std::string &host, const unsigned short port, const std::string &bundle, const std::string &fallback, std::string &used) {
  const std::wstring whost = utf8::cvt<std::wstring>(host);
  if (const HINTERNET session = WinHttpOpen(L"NSClient++", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)) {
    WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);
    if (const HINTERNET connection = WinHttpConnect(session, whost.c_str(), port, 0)) {
      if (const HINTERNET request =
              WinHttpOpenRequest(connection, L"HEAD", L"/", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)) {
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) WinHttpReceiveResponse(request, nullptr);
        WinHttpCloseHandle(request);
      }
      WinHttpCloseHandle(connection);
    }
    WinHttpCloseHandle(session);
  }
  // Exported next to the bundle and moved over it, so a failed export never
  // leaves the agent's bundle empty.
  const std::string fresh = bundle + ".update";
  std::list<std::string> errors;
  boost::system::error_code ec;
  if (nsclient::windows_ca::export_root_store(fresh, errors) > 0) {
    fs::rename(fresh, bundle, ec);
    if (!ec) {
      used = bundle;
      return true;
    }
  }
  fs::remove(fresh, ec);
  errors.clear();
  if (nsclient::windows_ca::export_root_store(fallback, errors) == 0) {
    fs::remove(fallback, ec);
    return false;
  }
  used = fallback;
  return true;
}
#endif

struct transport {
  const update_cli::options &opts;
  std::string agent;
  // Windows: whether the trust bundle has been refreshed once already, and
  // the bundle to verify against from then on, when it is not opts.ca.
  mutable bool trust_refreshed = false;
  mutable std::string refreshed_ca;
  // A private copy of the Windows store, for an account that may not
  // replace the agent's own; removed with this object.
  mutable std::string private_ca;

  ~transport() {
    if (private_ca.empty()) return;
    boost::system::error_code ec;
    fs::remove(private_ca, ec);
  }

  // Whether a failed request is worth one more try: on Windows, a
  // certificate that did not verify against the platform bundle, once.
  bool retry_after_refreshing_trust(const std::string &url, const std::string &message) const {
#ifdef WIN32
    if (trust_refreshed || !opts.ca_is_platform_bundle || message.find("certificate verify failed") == std::string::npos) return false;
    trust_refreshed = true;
    try {
      const http::parsed_url parsed = http::parse_url(url);
      if (parsed.protocol != "https") return false;
      unsigned short port = 443;
      if (!parsed.port.empty() && parsed.port.find_first_not_of("0123456789") == std::string::npos) port = static_cast<unsigned short>(std::stoi(parsed.port));
      boost::system::error_code ec;
      const fs::path fallback = fs::temp_directory_path(ec) / fs::unique_path("nscp-update-ca-%%%%-%%%%-%%%%.pem");
      if (ec) return false;
      private_ca = fallback.string();
      return refresh_windows_trust(parsed.host, port, opts.ca, private_ca, refreshed_ca);
    } catch (const std::exception &) {
      return false;
    }
#else
    (void)url;
    (void)message;
    return false;
#endif
  }

  http::http_client_options client_options(const http::parsed_url &url) const {
    if (url.host.empty() || (url.protocol != "https" && url.protocol != "http")) throw update_error("not an http(s) url");
    http::http_client_options o(url.protocol, opts.tls_version, opts.verify_mode, refreshed_ca.empty() ? opts.ca : refreshed_ca);
    o.timeout_seconds_ = opts.timeout_seconds;
    return o;
  }

  http::request request(const http::parsed_url &url, const std::string &accept, const bool http_1_1) const {
    http::request rq("GET", url.host, url.path);
    // HTTP/1.1 for the documents: an HTTP/1.0 answer has no chunking to
    // frame it, and the GitHub API then sends one it has not cached without
    // a length, ended by closing the connection - sometimes early. The
    // package stays on HTTP/1.0: it is streamed, which the chunked decoding
    // in fetch() is not, and its length is checked against the manifest.
    if (http_1_1) rq.version_ = http::request::version::http_1_1;
    rq.add_header("Accept", accept);
    // The GitHub API refuses a request without one.
    rq.add_header("User-Agent", agent);
    return rq;
  }

  static bool is_redirect(const unsigned int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

  static std::string next_hop(const std::string &url, const http::response &resp) {
    const auto location = resp.headers_.find("location");
    std::string next, error;
    if (!self_update::resolve_redirect(url, location == resp.headers_.end() ? std::string() : location->second, next, error)) throw update_error(error);
    return next;
  }

  // A small document, whole, following redirects.
  std::string get(std::string url, const std::string &accept) const {
    for (int hop = 0; hop <= max_redirects; ++hop) {
      try {
        const http::parsed_url parsed = http::parse_url(url);
        http::http_client_options o = client_options(parsed);
        o.max_response_bytes_ = max_document_bytes;
        http::simple_client client(o);
        const http::response resp = client.fetch(parsed.host, parsed.port, request(parsed, accept, true));
        if (is_redirect(resp.status_code_)) {
          url = next_hop(url, resp);
          continue;
        }
        if (!resp.is_2xx()) throw update_error("HTTP " + str::xtos(resp.status_code_));
        return resp.payload_;
      } catch (const update_error &e) {
        throw update_error(std::string(e.what()) + " from " + url);
      } catch (const std::exception &e) {
        // Not counted as a hop: the same url is asked again.
        if (retry_after_refreshing_trust(url, e.what())) {
          --hop;
          continue;
        }
        throw update_error(utf8::utf8_from_native(e.what()) + " (" + url + ")");
      }
    }
    throw update_error("too many redirects fetching " + url);
  }

  // A package, streamed to `file` and hashed on the way so what is verified
  // is what arrived rather than what is later read back. Stops as soon as
  // more than `expected_size` bytes have come in. Returns the digest.
  std::string download(std::string url, const fs::path &file, const unsigned long long expected_size) const {
    for (int hop = 0; hop <= max_redirects; ++hop) {
      try {
        const http::parsed_url parsed = http::parse_url(url);
        http::simple_client client(client_options(parsed));
        client.connect_and_send(parsed.host, parsed.port, request(parsed, "application/octet-stream", false));
        boost::asio::streambuf buffer;
        const http::response resp = client.read_result(buffer);
        if (is_redirect(resp.status_code_)) {
          url = next_hop(url, resp);
          continue;
        }
        if (!resp.is_2xx()) throw update_error("HTTP " + str::xtos(resp.status_code_));
        const auto encoding = resp.headers_.find("transfer-encoding");
        if (encoding != resp.headers_.end() && !boost::iequals(encoding->second, "identity"))
          throw update_error("the server sent the package with Transfer-Encoding " + encoding->second + ", which is not supported");

        std::ofstream out(file.string().c_str(), std::ios::binary | std::ios::trunc);
        if (!out) throw update_error("cannot write " + file.string());
        onboarding::sha256_stream digest;
        unsigned long long received = 0;
        const auto drain = [&]() {
          const std::size_t n = buffer.size();
          if (n == 0) return;
          const std::string chunk(boost::asio::buffers_begin(buffer.data()), boost::asio::buffers_end(buffer.data()));
          buffer.consume(n);
          received += n;
          if (received > expected_size) throw update_error("the download is larger than the " + str::xtos(expected_size) + " bytes the manifest lists");
          digest.update(chunk);
          out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
          if (!out) throw update_error("failed writing " + file.string() + " (disk full?)");
        };
        drain();
        boost::system::error_code error;
        while (client.is_open() && client.read_some(buffer, error)) drain();
        drain();
        out.close();
        if (!out) throw update_error("failed writing " + file.string() + " (disk full?)");
        if (received != expected_size)
          throw update_error("the download ended after " + str::xtos(received) + " of " + str::xtos(expected_size) + " bytes" +
                             (error && error != boost::asio::error::eof ? ": " + utf8::utf8_from_native(error.message()) : std::string()));
        return digest.hex_final();
      } catch (const update_error &e) {
        throw update_error(std::string(e.what()) + " from " + url);
      } catch (const std::exception &e) {
        // Not counted as a hop: the same url is asked again.
        if (retry_after_refreshing_trust(url, e.what())) {
          --hop;
          continue;
        }
        throw update_error(utf8::utf8_from_native(e.what()) + " (" + url + ")");
      }
    }
    throw update_error("too many redirects fetching " + url);
  }
};

std::string read_text_file(const std::string &path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  if (!in) throw update_error("cannot read " + path);
  std::ostringstream os;
  os << in.rdbuf();
  return os.str();
}

self_update::platform detect_platform() {
  self_update::platform p;
#if defined(_M_ARM64) || defined(__aarch64__)
  p.arch = "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
  p.arch = "x64";
#elif defined(_M_IX86) || defined(__i386__)
  p.arch = "x86";
#else
  p.arch = "unknown";
#endif
#if defined(WIN32)
  p.os = "windows";
#ifdef NSCP_UPDATE_LEGACY_WINDOWS
  p.legacy_windows = true;
#endif
#elif defined(__APPLE__)
  p.os = "macos";
#elif defined(__linux__)
  p.os = "linux";
  self_update::apply_os_release(distro_release::read(), p);
#else
  p.os = "unknown";
#endif
  return p;
}

bool can_install(std::string &why) {
#ifdef WIN32
  if (!IsUserAnAdmin()) {
    why = "Installing an update needs an elevated prompt (Run as administrator), or the SYSTEM account.";
    return false;
  }
#else
  if (::geteuid() != 0) {
    why = "Installing an update needs root: run it with sudo.";
    return false;
  }
#endif
  return true;
}

#ifndef WIN32
// Where a system tool lives, looked up in the system directories rather than
// through $PATH: this runs as root, and what it runs must not depend on the
// environment of whoever - or whatever - started it. Empty when it is absent.
std::string find_tool(const std::string &tool) {
  for (const char *dir : {"/usr/bin/", "/bin/", "/usr/sbin/", "/sbin/"}) {
    const std::string candidate = dir + tool;
    if (::access(candidate.c_str(), X_OK) == 0) return candidate;
  }
  return "";
}

std::string self_path() {
#if defined(__APPLE__)
  char buffer[4096];
  uint32_t size = sizeof(buffer);
  if (_NSGetExecutablePath(buffer, &size) == 0) return buffer;
  return "";
#else
  // Read before the package is replaced: afterwards the link names the
  // deleted file, while this path names whatever the package put there.
  boost::system::error_code ec;
  const fs::path self = fs::read_symlink("/proc/self/exe", ec);
  return ec ? std::string() : self.string();
#endif
}

// Whether the package manager knows an installed `nscp` package. A build from
// source or an unpacked archive has nothing for a package to replace:
// installing one would put a second agent next to it.
bool installed_from_package(const self_update::package_kind kind) {
  if (kind == self_update::package_kind::deb) {
    const std::string tool = find_tool("dpkg-query");
    if (tool.empty()) return false;
    const system_exec::exec_result r = system_exec::run({tool, "-W", "-f=${Status}", "nscp"});
    return r.started && r.exit_code == 0 && r.output.find("install ok installed") != std::string::npos;
  }
  if (kind == self_update::package_kind::rpm) {
    const std::string tool = find_tool("rpm");
    if (tool.empty()) return false;
    const system_exec::exec_result r = system_exec::run({tool, "-q", "nscp"});
    return r.started && r.exit_code == 0;
  }
  return true;
}
#endif

#ifdef WIN32
std::wstring quote(const std::string &arg) {
  const std::wstring w = utf8::cvt<std::wstring>(arg);
  if (w.find(L' ') == std::wstring::npos) return w;
  // A property is quoted as NAME="value": msiexec does not take the name
  // inside the quotes.
  const std::wstring::size_type eq = w.find(L'=');
  if (eq != std::wstring::npos && eq < w.find(L' ') && w[0] != L'/') return w.substr(0, eq + 1) + L"\"" + w.substr(eq + 1) + L"\"";
  return L"\"" + w + L"\"";
}

// This program's own nscp.exe.
fs::path self_exe() {
  std::vector<wchar_t> buffer(32768);
  const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (length == 0 || length >= buffer.size()) throw update_error("cannot tell where nscp.exe is installed");
  return fs::path(std::wstring(buffer.data(), length));
}

// Where Windows Installer has the agent's nscp.exe, by the component the
// installer registers it under (NSCPEXE in installers/installer-NSCP/
// Product.wxs); empty when no MSI installed one.
fs::path msi_installed_exe() {
  std::vector<wchar_t> buffer(32768);
  DWORD length = static_cast<DWORD>(buffer.size());
  const INSTALLSTATE state = MsiLocateComponentW(L"{5C45463A-4AE9-4325-96DB-6E239C034F93}", buffer.data(), &length);
  if (state != INSTALLSTATE_LOCAL && state != INSTALLSTATE_SOURCE) return fs::path();
  return fs::path(std::wstring(buffer.data(), length));
}

// Whether this nscp.exe is the one the installer put there. An unpacked copy
// must not run the installer: it would be told to install into the copy's
// folder, and the installed agent would be moved there without its settings.
//
// `folder` is where Windows Installer has the agent, in its own spelling of
// the path. That spelling, not the one this program was started with, is
// what the installer is given: started as C:\PROGRA~1\NSCLIE~1\nscp.exe the
// two name one folder, but the installer takes the short form for another
// one, installs there and then removes "the old version" - the files it has
// just written.
bool installed_from_msi(std::string &folder, std::string &why) {
  const fs::path installed = msi_installed_exe();
  const fs::path self = self_exe();
  if (installed.empty()) {
    why = "This agent was not installed with the NSClient++ installer: it was unpacked from an archive or built from source. Not installing over it.";
    return false;
  }
  boost::system::error_code ec;
  if (!fs::equivalent(installed, self, ec) || ec) {
    why = "This is " + self.string() + ", but the installed agent is " + installed.string() + ". Run the update from the installed agent.";
    return false;
  }
  folder = installed.parent_path().string();
  return true;
}

// Start the installer and let go of it. It cannot be waited for: it replaces
// nscp.exe, and a running nscp.exe is a file in use that Windows Installer
// then defers to the next reboot.
void start_detached(const std::vector<std::string> &argv) {
  // msiexec by its full path: CreateProcess would otherwise look in this
  // program's folder and the current directory before the system one, and
  // this runs elevated.
  wchar_t system_dir[MAX_PATH + 1] = {};
  const UINT length = GetSystemDirectoryW(system_dir, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) throw update_error("cannot find the Windows system directory");
  std::wstring command_line = L"\"" + std::wstring(system_dir) + L"\\" + utf8::cvt<std::wstring>(argv.front()) + L".exe\"";
  for (std::size_t i = 1; i < argv.size(); ++i) command_line += L" " + quote(argv[i]);
  std::vector<wchar_t> mutable_line(command_line.begin(), command_line.end());
  mutable_line.push_back(L'\0');
  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  const DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
  // Out of the job first - Task Scheduler and some remote shells run us in
  // one that ends its processes with us - and without that where the job
  // does not allow leaving it.
  BOOL ok = CreateProcessW(nullptr, mutable_line.data(), nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi);
  if (!ok) ok = CreateProcessW(nullptr, mutable_line.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi);
  if (!ok) throw update_error("failed to start msiexec: error " + str::xtos(GetLastError()));
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
}
#endif

fs::path prepare_directory(const update_cli::options &opts, const bool installing, bool &is_temporary) {
  boost::system::error_code ec;
  if (!opts.directory.empty()) {
    is_temporary = false;
    const fs::path dir(opts.directory);
    fs::create_directories(dir, ec);
    if (!fs::is_directory(dir)) throw update_error("cannot use " + dir.string() + " as the download directory");
    return dir;
  }
  // A fresh directory only this account can enter: the package sits in it
  // between being verified and being installed, and nobody else may be able
  // to swap it in that window.
  is_temporary = true;
  const fs::path dir = fs::temp_directory_path() / fs::unique_path("nscp-update-%%%%-%%%%-%%%%-%%%%");
#ifdef WIN32
  // Only what gets installed needs guarding from other accounts, and only an
  // administrator gets that far. A download alone may be an ordinary user's,
  // who could not write into a folder for SYSTEM and Administrators; theirs
  // is an ordinary folder in their own temporary directory.
  if (!installing) {
    if (!fs::create_directory(dir, ec) || ec) throw update_error("cannot create " + dir.string() + (ec ? ": " + utf8::utf8_from_native(ec.message()) : ""));
    return dir;
  }
  // Created with its access list rather than restricted afterwards, and
  // protected so it takes nothing from the temporary folder it is in: full
  // control for SYSTEM and Administrators, nobody else.
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr))
    throw update_error("cannot build the access list for " + dir.string() + ": error " + str::xtos(GetLastError()));
  SECURITY_ATTRIBUTES attributes = {};
  attributes.nLength = sizeof(attributes);
  attributes.lpSecurityDescriptor = descriptor;
  const BOOL created = CreateDirectoryW(dir.wstring().c_str(), &attributes);
  const DWORD create_error = GetLastError();
  LocalFree(descriptor);
  if (!created) throw update_error("cannot create " + dir.string() + ": error " + str::xtos(create_error));
#else
  if (!fs::create_directory(dir, ec) || ec) throw update_error("cannot create " + dir.string() + (ec ? ": " + utf8::utf8_from_native(ec.message()) : ""));
  if (::chmod(dir.string().c_str(), 0700) != 0) throw update_error("cannot restrict " + dir.string());
#endif
  return dir;
}

std::string releases_url(const update_cli::options &opts) {
  std::string url = opts.url;
  while (!url.empty() && url.back() == '/') url.pop_back();
  // Only a url that names the release collection is extended; anything else
  // (a mirror serving one static document) is fetched as given.
  if (!boost::algorithm::ends_with(url, "/releases")) return url;
  if (!opts.to.empty()) return url + "/tags/" + opts.to;
  // /releases/latest is the newest stable release; the list is needed only
  // to see pre-releases.
  return opts.include_prerelease ? url : url + "/latest";
}

}  // namespace

int update_cli::run(const options &opts, const std::string &running_version, std::ostream &out, std::ostream &err) {
  fs::path directory;
  bool temporary_directory = false;
  const auto cleanup = [&directory, &temporary_directory]() {
    if (!temporary_directory || directory.empty()) return;
    boost::system::error_code ec;
    fs::remove_all(directory, ec);
  };
  try {
    self_update::version running;
    if (!self_update::parse_version(running_version, running)) {
      err << "Cannot tell which version this is (" << running_version << "): not updating a build without a release version." << std::endl;
      return 1;
    }
    if (!opts.to.empty()) {
      self_update::version wanted;
      if (!self_update::parse_version(opts.to, wanted) || wanted.to_string() != opts.to) {
        err << "--to takes a release version such as 0.30.3, not '" << opts.to << "'." << std::endl;
        return 1;
      }
    }
    const bool installing = !opts.check && !opts.download_only;
#ifdef WIN32
    // Where Windows Installer has the agent; set once that is established.
    std::string install_location;
#endif

    // Everything that can be refused without touching the network first: a
    // scheduled job on a host that can never update should not download the
    // release listing to find that out.
    std::vector<std::string> keys;
    if (opts.public_key_files.empty()) {
      keys = self_update::release_public_keys();
    } else {
      for (const std::string &file : opts.public_key_files) keys.push_back(read_text_file(file));
    }
    if (keys.empty() && !opts.check) {
      err << "This build carries no release signing key, so it cannot verify an update." << std::endl;
      err << "Pass the key the release was signed with: --public-key <file.pem>." << std::endl;
      return 1;
    }
    std::string suffix = opts.asset;
    if (suffix.empty() && !opts.check) {
      std::string why;
      if (!self_update::select_asset_suffix(detect_platform(), suffix, why)) {
        err << "Cannot choose a package for this host: " << why << "." << std::endl;
        return 1;
      }
    }
    if (installing) {
      std::string why;
      if (!can_install(why)) {
        err << why << std::endl;
        err << "Use --check to only look for an update, or --download-only to fetch and verify the package." << std::endl;
        return 1;
      }
    }

    const transport http{opts, user_agent(running.to_string())};

    self_update::release release;
    std::string error;
    if (!self_update::parse_release(http.get(releases_url(opts), "application/vnd.github+json"), opts.include_prerelease, release, error)) {
      err << "Cannot read the release listing: " << error << "." << std::endl;
      return 1;
    }
    self_update::version latest;
    if (!self_update::parse_version(release.tag, latest)) {
      err << "The release is tagged '" << release.tag << "', which is not a version." << std::endl;
      return 1;
    }
    const std::string latest_version = latest.to_string();
    // --to names the release; the server only gets to deliver it. Without
    // this a listing could answer a request for one version with another
    // signed release, and --allow-downgrade would let it through.
    if (!opts.to.empty() && latest_version != opts.to) {
      err << "Asked for release " << opts.to << ", but the server answered with " << latest_version << ". Not installing a release other than the one named."
          << std::endl;
      return 1;
    }
    const int order = self_update::compare(latest, running);
    if (order == 0 || (order < 0 && opts.to.empty())) {
      out << "NSClient++ " << running.to_string() << " is up to date";
      if (order < 0) out << " (the latest release is " << latest_version << ")";
      out << "." << std::endl;
      return 0;
    }
    if (order < 0 && !opts.allow_downgrade) {
      err << latest_version << " is older than the running " << running.to_string() << ". Pass --allow-downgrade to go back to it." << std::endl;
      return 1;
    }
#ifdef WIN32
    // The MSI refuses to install over a newer version, and it is started
    // detached, so that refusal would never be seen here.
    if (order < 0 && installing) {
      err << "The Windows installer does not install " << latest_version << " over the newer " << running.to_string()
          << ": uninstall NSClient++ first, then install " << latest_version << ". --download-only fetches and verifies the package." << std::endl;
      return 1;
    }
#endif
    out << (order > 0 ? "Update available: " : "Downgrade: ") << running.to_string() << " -> " << latest_version << std::endl;
    if (opts.check) return 0;

    // The manifest: the one thing that is trusted, once its signature holds.
    const std::string manifest_name = self_update::manifest_file_name(latest_version);
    const std::string manifest_url = release.url_of(manifest_name);
    const std::string signature_url = release.url_of(manifest_name + ".sig");
    if (manifest_url.empty() || signature_url.empty()) {
      err << "Release " << latest_version << " has no signed manifest (" << manifest_name << " and " << manifest_name
          << ".sig), so it cannot be verified. Releases older than the self-update feature have none: install it by hand." << std::endl;
      return 1;
    }
    const std::string manifest_bytes = http.get(manifest_url, "application/octet-stream");
    const std::string signature = http.get(signature_url, "application/octet-stream");
    if (!self_update::verify_manifest(keys, manifest_bytes, signature, error)) {
      err << "Refusing release " << latest_version << ": its manifest is not signed by the release key (" << error << ")." << std::endl;
      return 1;
    }
    self_update::manifest manifest;
    if (!self_update::parse_manifest(manifest_bytes, manifest, error)) {
      err << "Refusing release " << latest_version << ": " << error << "." << std::endl;
      return 1;
    }
    // A validly signed manifest of another release, served under this tag, is
    // how a downgrade would be smuggled past the version check above.
    if (manifest.version != latest_version) {
      err << "Refusing release " << latest_version << ": its manifest is for " << manifest.version << "." << std::endl;
      return 1;
    }

    const std::string asset_name = self_update::asset_file_name(latest_version, suffix);
    const self_update::manifest_asset *asset = manifest.find(asset_name);
    if (asset == nullptr) {
      err << "Release " << latest_version << " has no " << asset_name << " in its manifest: no package was built for this host." << std::endl;
      return 1;
    }
    const self_update::package_kind kind = self_update::kind_of(asset_name);
    if (installing && kind == self_update::package_kind::unknown) {
      err << asset_name << " is not an installable package. Use --download-only to fetch it." << std::endl;
      return 1;
    }
#ifdef WIN32
    if (installing && kind == self_update::package_kind::msi && !installed_from_msi(install_location, error)) {
      err << error << std::endl;
      return 1;
    }
#else
    if (installing && !installed_from_package(kind)) {
      err << "This host has no installed 'nscp' package for " << asset_name
          << " to upgrade: the agent was built from source or unpacked from an archive. Not installing a second copy next to it." << std::endl;
      return 1;
    }
#endif
    const std::string asset_url = release.url_of(asset_name);
    if (asset_url.empty()) {
      err << "Release " << latest_version << " lists " << asset_name << " in its manifest but does not offer it for download." << std::endl;
      return 1;
    }

    directory = prepare_directory(opts, installing, temporary_directory);
    const fs::path file = directory / asset_name;
    // Under another name until it is verified: a file with the package's
    // name in the download directory is always one that passed.
    const fs::path partial = directory / (asset_name + ".part");
    out << "Downloading " << asset_name << " (" << asset->size << " bytes)" << std::endl;
    std::string digest;
    try {
      digest = http.download(asset_url, partial, asset->size);
    } catch (...) {
      boost::system::error_code ec;
      fs::remove(partial, ec);
      throw;
    }
    if (digest != asset->sha256) {
      boost::system::error_code ec;
      fs::remove(partial, ec);
      cleanup();
      err << "Refusing " << asset_name << ": its SHA-256 is " << digest << ", the signed manifest lists " << asset->sha256 << "." << std::endl;
      return 1;
    }
    {
      boost::system::error_code ec;
      fs::rename(partial, file, ec);
      if (ec) {
        fs::remove(partial, ec);
        throw update_error("cannot write " + file.string());
      }
    }
    out << "Verified " << asset_name << " against the signed manifest (sha256 " << digest << ")" << std::endl;

    if (opts.download_only) {
      // The caller asked for the file, so it stays, temporary directory or not.
      out << "Downloaded to " << file.string() << std::endl;
      return 0;
    }

#ifdef WIN32
    const fs::path log = directory / (asset_name + ".log");
    self_update::installer_tools tools;
    tools.install_location = install_location;
    start_detached(self_update::install_command(kind, file.string(), log.string(), tools));
    // Not "installed": the installer has only been started, and it cannot be
    // waited for (see start_detached). The version is what tells.
    out << "Started the installer for " << latest_version << ". It stops the service, replaces the files and starts it again." << std::endl;
    out << "Check the result with `nscp --version` in a minute; the installer log is " << log.string() << std::endl;
    return 0;
#else
    self_update::installer_tools tools;
    tools.apt_get = !find_tool("apt-get").empty();
    tools.dnf = !find_tool("dnf").empty();
    tools.yum = !find_tool("yum").empty();
    tools.downgrade = order < 0;
    const std::string self = self_path();
    std::vector<std::string> command = self_update::install_command(kind, file.string(), "", tools);
    // install_command names the tool; run it from where the system keeps it.
    if (command.front().find('/') == std::string::npos) {
      const std::string tool = find_tool(command.front());
      if (tool.empty()) {
        cleanup();
        err << "Cannot install " << asset_name << ": there is no " << command.front() << " on this host." << std::endl;
        return 1;
      }
      command.front() = tool;
    }
    ::setenv("DEBIAN_FRONTEND", "noninteractive", 1);
    out << "Installing with " << command.front() << std::endl;
    const system_exec::exec_result result =  // No output limit: reaching one ends the child, and what is ended here is
                                             // a package manager in the middle of replacing the agent.
        system_exec::run(command, install_timeout_ms, 0, true);
    cleanup();
    if (!result.started || result.exit_code != 0) {
      err << "The installer failed";
      if (result.timed_out)
        err << " (gave up after " << install_timeout_ms / 60000 << " minutes)";
      else if (result.started)
        err << " (exit code " << result.exit_code << ")";
      else
        err << " to start (" << result.failure << ")";
      err << ":" << std::endl << result.output << result.error_output << std::endl;
      return 1;
    }
    // The installer exiting 0 says the package manager is content, not that
    // the agent on disk is the new one. Ask the binary.
    if (!self.empty()) {
      const system_exec::exec_result installed = system_exec::run({self, "--version"});
      self_update::version now;
      const std::size_t marker = installed.output.find("Version: ");
      if (marker == std::string::npos || !self_update::parse_version(installed.output.substr(marker + 9), now) || self_update::compare(now, latest) != 0) {
        err << "The installer reported success, but " << self << " is not version " << latest_version << ":" << std::endl
            << (installed.output.empty() ? "(no answer)" : installed.output) << std::endl;
        return 1;
      }
    }
    out << "Updated NSClient++ " << running.to_string() << " -> " << latest_version << std::endl;
    return 0;
#endif
  } catch (const std::exception &e) {
    cleanup();
    err << "Update failed: " << utf8::utf8_from_native(e.what()) << std::endl;
    return 1;
  }
}
