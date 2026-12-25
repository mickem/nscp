// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/asio.hpp>
#include <boost/filesystem.hpp>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <net/socket/socket_helpers.hpp>
#include <sstream>
#include <str/format.hpp>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <vector>
#if defined(USE_SSL) && !defined(WIN32)
#define OPENSSL_NO_CRYPTO_MDEBUG
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/x509v3.h>
#endif
#ifdef USE_SSL
// Pulled in here (not gated on !WIN32) because extract_peer_subject_dn
// needs the X509/BIO/SSL_get_peer_certificate symbols on every platform
// that builds with SSL support. boost::asio::ssl already drags openssl
// in on Windows, so this is just making the symbol visibility explicit.
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
// GENERAL_NAMES / the subjectAltName decoder. Included for every SSL build,
// not just non-Windows: peer_certificate_details() needs it everywhere. It has
// to stay ahead of windows.h, which is what the ordering below already
// guarantees - wincrypt.h redefines X509_NAME and friends as macros.
#include <openssl/x509v3.h>
// Under USE_SSL, and here rather than with the other project headers above:
// it names TLS1_2_VERSION and friends, so it needs <openssl/ssl.h> first and
// must not be pulled into a build without SSL - on Windows the OpenSSL include
// directory is only on the path for the targets that link it, so an
// unconditional include broke every module test that compiles this file
// without SSL.
#include <net/tls_versions.hpp>
#endif
#ifdef WIN32
// After boost/asio.hpp, which pulls winsock2.h in first; accctrl/aclapi then
// depend on windows.h's types.
#include <windows.h>
//
#include <accctrl.h>
#include <aclapi.h>
#include <io.h>
//
#include <win/service_account.hpp>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ip = boost::asio::ip;

std::list<std::string> socket_helpers::connection_info::validate() const { return validate_ssl(); }

namespace {
std::string keep_verbatim(std::string value) { return value; }

// Find the address this machine is best known by in the given family, for the
// ${address_ipv4} / ${address_ipv6*} placeholders (#349). Loopback, link-local
// and unspecified addresses never identify a host to a remote monitoring
// server, so they are rejected everywhere; none() means "this machine has no
// usable address in this family" and the caller leaves the token unresolved.
boost::optional<ip::address> discover_local_address(const bool ipv6) {
  // Routing-table probe: connecting a UDP socket sends no packet, it only asks
  // the kernel which source address it would use for that destination - which
  // is exactly the address a remote server would see this machine as. The
  // probe destinations are from the documentation ranges (TEST-NET-3 and
  // 2001:db8::/32) so nothing real is ever addressed.
  try {
    boost::asio::io_context io;
    ip::udp::socket probe(io);
    const ip::udp::endpoint target =
        ipv6 ? ip::udp::endpoint(ip::make_address_v6("2001:db8::1"), 53) : ip::udp::endpoint(ip::make_address_v4("203.0.113.1"), 53);
    probe.connect(target);
    const ip::address addr = probe.local_endpoint().address();
    if (!addr.is_loopback() && !addr.is_unspecified() && !(addr.is_v6() && addr.to_v6().is_link_local())) return addr;
  } catch (const std::exception &) {
    // No route in this family (common for IPv6) - try the resolver below.
  }
  // Fall back to what the host name resolves to. This can disagree with the
  // routing answer (a 127.0.1.1 hosts-file entry, a multi-homed machine), so
  // it is only consulted when the routing probe has nothing to offer.
  try {
    boost::asio::io_context io;
    ip::udp::resolver resolver(io);
    for (const auto &entry : resolver.resolve(ipv6 ? ip::udp::v6() : ip::udp::v4(), ip::host_name(), "")) {
      const ip::address addr = entry.endpoint().address();
      if (addr.is_loopback() || addr.is_unspecified()) continue;
      if (addr.is_v6() && addr.to_v6().is_link_local()) continue;
      return addr;
    }
  } catch (const std::exception &) {
  }
  return boost::none;
}

// One host name placeholder substitution pass; `prep` is applied to every
// value before it is spliced in (identity for a host name spec, the path
// sanitizer for a string that ends up on the file system).
std::string expand_placeholders_with(std::string spec, std::string (*prep)(std::string)) {
  // Nothing to resolve, and asking the OS for its host name or addresses is
  // not free (and can even throw): a settings context or an attachment path
  // usually has no placeholder at all. Every token starts with ${host,
  // ${domain or ${address_ip, so this also skips a spec that only carries path
  // tokens (${shared-path}).
  const bool has_name_token = spec.find("${host") != std::string::npos || spec.find("${domain") != std::string::npos;
  const bool has_address_token = spec.find("${address_ip") != std::string::npos;
  if (!has_name_token && !has_address_token) return spec;

  if (has_name_token) {
    std::string host_name;
    try {
      host_name = ip::host_name();
    } catch (const std::exception &) {
      // No host name to substitute with. Leave the placeholders alone rather
      // than let a failing gethostname() abort settings boot - the callers all
      // have a defined answer for an unresolved token.
      host_name.clear();
    }
    if (!host_name.empty()) {
      // The full name exactly as the system reports it. ${host} stops at the
      // first '.', so without this there is no way to get the fqdn from inside
      // a template - only by setting the whole spec to "auto", which a
      // template cannot do.
      str::utils::replace(spec, "${hostname_uc}", prep(boost::algorithm::to_upper_copy(host_name)));
      str::utils::replace(spec, "${hostname_lc}", prep(boost::algorithm::to_lower_copy(host_name)));
      str::utils::replace(spec, "${hostname}", prep(host_name));

      const str::utils::token dn = str::utils::getToken(host_name, '.');
      str::utils::replace(spec, "${host}", prep(dn.first));
      str::utils::replace(spec, "${domain}", prep(dn.second));
      str::utils::replace(spec, "${host_uc}", prep(boost::algorithm::to_upper_copy(dn.first)));
      str::utils::replace(spec, "${domain_uc}", prep(boost::algorithm::to_upper_copy(dn.second)));
      str::utils::replace(spec, "${host_lc}", prep(boost::algorithm::to_lower_copy(dn.first)));
      str::utils::replace(spec, "${domain_lc}", prep(boost::algorithm::to_lower_copy(dn.second)));
    }
  }

  if (has_address_token) {
    // A machine with no usable address in a family keeps that family's tokens
    // unresolved, same as the host name tokens above when gethostname() fails.
    if (spec.find("${address_ipv4}") != std::string::npos) {
      if (const boost::optional<ip::address> v4 = discover_local_address(false)) str::utils::replace(spec, "${address_ipv4}", prep(v4.value().to_string()));
    }
    if (spec.find("${address_ipv6") != std::string::npos) {
      if (const boost::optional<ip::address> v6 = discover_local_address(true)) {
        const ip::address_v6 addr = v6.value().to_v6();
        str::utils::replace(spec, "${address_ipv6_lc_comp}", prep(socket_helpers::format_ipv6(addr, false, true)));
        str::utils::replace(spec, "${address_ipv6_lc_uncomp}", prep(socket_helpers::format_ipv6(addr, false, false)));
        str::utils::replace(spec, "${address_ipv6_uc_comp}", prep(socket_helpers::format_ipv6(addr, true, true)));
        str::utils::replace(spec, "${address_ipv6_uc_uncomp}", prep(socket_helpers::format_ipv6(addr, true, false)));
        str::utils::replace(spec, "${address_ipv6_lc}", prep(socket_helpers::format_ipv6(addr, false, true)));
        str::utils::replace(spec, "${address_ipv6_uc}", prep(socket_helpers::format_ipv6(addr, true, true)));
        str::utils::replace(spec, "${address_ipv6}", prep(socket_helpers::format_ipv6(addr, false, true)));
      }
    }
  }
  return spec;
}
}  // namespace

std::string socket_helpers::format_ipv6(const boost::asio::ip::address_v6 &address, const bool uppercase, const bool compressed) {
  std::string formatted;
  if (compressed) {
    // to_string() is the RFC 5952 canonical form: lowercase hex digits with
    // the longest zero run elided.
    formatted = address.to_string();
  } else {
    // All eight groups, zero-padded to four digits: the fixed-width form some
    // inventory/monitoring systems key their host records on.
    const boost::asio::ip::address_v6::bytes_type bytes = address.to_bytes();
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < bytes.size(); i += 2) {
      if (i > 0) oss << ':';
      oss << std::setw(2) << static_cast<unsigned int>(bytes[i]) << std::setw(2) << static_cast<unsigned int>(bytes[i + 1]);
    }
    formatted = oss.str();
  }
  if (uppercase) boost::algorithm::to_upper(formatted);
  return formatted;
}

std::string socket_helpers::sanitize_path_component(std::string value) {
  // gethostname() is not fully under the operator's control - DHCP can set it
  // on some systems - so a value substituted into a local path must not be
  // able to smuggle in a separator or a ".." component. A real host name is
  // RFC-952 material (letters, digits, '-', '.' between labels), so mapping
  // everything else to '_' cannot change a legitimate setup.
  bool only_dots = !value.empty();
  for (char &c : value) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) c = '_';
    if (c != '.') only_dots = false;
  }
  // "." or ".." as a whole component is a path, not a name.
  if (only_dots) return "_";
  return value;
}

std::string socket_helpers::expand_hostname_placeholders(std::string spec) { return expand_placeholders_with(std::move(spec), keep_verbatim); }

std::string socket_helpers::expand_hostname_placeholders_in_path(std::string spec) {
  return expand_placeholders_with(std::move(spec), &socket_helpers::sanitize_path_component);
}

std::string socket_helpers::expand_hostname(std::string spec) {
  // The "auto" shorthands reinterpret the whole spec, so they only apply where
  // the string *is* a host name - not to the strings which merely contain a
  // placeholder (a settings context, an attachment target).
  if (spec == "auto") return ip::host_name();
  if (spec == "auto-lc") return boost::algorithm::to_lower_copy(ip::host_name());
  if (spec == "auto-uc") return boost::algorithm::to_upper_copy(ip::host_name());
  return expand_hostname_placeholders(std::move(spec));
}
socket_helpers::owner_handoff socket_helpers::adopt_file_owner(const std::string &path, const std::string &reference, std::string &error) {
#ifdef WIN32
  if (reference.empty()) return owner_handoff::not_needed;
  const nsclient::service_account::identity service = nsclient::service_account::resolve();
  // The service itself, or nobody to give anything to.
  if (nsclient::service_account::extra_entry(service).empty() || nsclient::service_account::caller_is_service(service)) return owner_handoff::not_needed;
  switch (nsclient::service_account::grant_access(path, service, error)) {
    case nsclient::service_account::grant_result::granted:
      return owner_handoff::handed_over;
    case nsclient::service_account::grant_result::failed:
      return owner_handoff::failed;
    default:
      return owner_handoff::not_needed;
  }
#else
  if (reference.empty() || ::geteuid() != 0) {
    // Only root can give a file away, and an unprivileged run already writes
    // as whoever will read it.
    return owner_handoff::not_needed;
  }
  struct stat reference_stat = {};
  if (::stat(reference.c_str(), &reference_stat) != 0 || !S_ISDIR(reference_stat.st_mode)) {
    // Nothing to copy the owner from (a from-source install that never created
    // the state directory). Leaving ownership alone is the safe answer.
    return owner_handoff::not_needed;
  }
  if (reference_stat.st_uid == 0 && reference_stat.st_gid == 0) {
    // Root owns the reference too: an install that runs everything as root.
    return owner_handoff::not_needed;
  }
  const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    error = "Failed to open " + path + " to hand it to the owner of " + reference + ": " + std::strerror(errno);
    return owner_handoff::failed;
  }
  struct stat st = {};
  if (::fstat(fd, &st) != 0) {
    error = "Failed to inspect " + path + ": " + std::strerror(errno);
    ::close(fd);
    return owner_handoff::failed;
  }
  if (st.st_uid == reference_stat.st_uid && st.st_gid == reference_stat.st_gid) {
    // Already the service's - a re-run over the file an earlier run handed
    // over. Decided before the "ours to give" check below, which it would
    // otherwise fail: the file is no longer root's.
    ::close(fd);
    return owner_handoff::not_needed;
  }
  const bool ours = st.st_uid == ::geteuid();
  const bool plain_file = S_ISREG(st.st_mode) && st.st_nlink == 1;
  if (!ours || !(plain_file || S_ISDIR(st.st_mode))) {
    // Not the plain file or directory we just created: a hardlink somebody
    // planted, or a file that already belongs to someone. Neither is ours to
    // hand over.
    ::close(fd);
    error = "Refusing to change the owner of " + path + ": it is not a regular file (with a single link) or directory owned by this process";
    return owner_handoff::failed;
  }
  const bool ok = ::fchown(fd, reference_stat.st_uid, reference_stat.st_gid) == 0;
  if (!ok) error = "Failed to change the owner of " + path + ": " + std::strerror(errno);
  ::close(fd);
  return ok ? owner_handoff::handed_over : owner_handoff::failed;
#endif
}

bool socket_helpers::is_private_to_caller(const std::string &path) {
#ifdef WIN32
  static_cast<void>(path);
  return false;
#else
  struct stat st = {};
  if (::lstat(path.c_str(), &st) != 0) return false;
  return S_ISREG(st.st_mode) && st.st_uid == ::geteuid() && (st.st_mode & (S_IRWXG | S_IRWXO)) == 0;
#endif
}

std::string socket_helpers::service_account_name(const std::string &reference) {
#ifdef WIN32
  static_cast<void>(reference);
  const nsclient::service_account::identity service = nsclient::service_account::resolve();
  return "the account the service runs as" + (service.name.empty() ? std::string() : " (" + service.name + ")");
#else
  return "the owner of " + reference;
#endif
}

std::string socket_helpers::service_repair_hint(const std::string &target, const std::string &reference, const bool recursive) {
#ifdef WIN32
  static_cast<void>(reference);
  const std::string sid = nsclient::service_account::extra_entry(nsclient::service_account::resolve());
  boost::system::error_code ec;
  const bool directory = recursive || boost::filesystem::is_directory(target, ec);
  return nsclient::service_account::icacls_hint({target, directory}, sid.empty() ? "ACCOUNT" : "*" + sid);
#else
  return std::string("chown ") + (recursive ? "-R " : "") + "--reference=" + reference + " " + target;
#endif
}

std::string socket_helpers::service_access_warning(const std::vector<std::string> &paths, const std::string &reference, const bool write) {
#ifdef WIN32
  static_cast<void>(reference);
  static_cast<void>(write);
  return nsclient::service_account::access_warning(nsclient::service_account::resolve(), paths);
#else
  // Who the service is, as far as the disk says so: the owner of the state
  // directory, or where that is missing or root's, of the folder the file was
  // put in.
  struct stat owner = {};
  std::string whose;
  std::vector<std::string> candidates{reference};
  for (const std::string &path : paths) {
    struct stat st = {};
    if (::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) candidates.push_back(boost::filesystem::path(path).parent_path().string());
  }
  for (const std::string &candidate : candidates) {
    struct stat st = {};
    if (candidate.empty() || ::stat(candidate.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid == 0) continue;
    owner = st;
    whose = candidate;
    break;
  }
  if (whose.empty()) return std::string();
  std::vector<nsclient::service_account::created_path> unusable;
  for (const std::string &path : paths) {
    struct stat st = {};
    if (path.empty() || ::stat(path.c_str(), &st) != 0) continue;
    if (!nsclient::service_account::can_use({st.st_uid, st.st_gid, static_cast<unsigned long>(st.st_mode & 0777), S_ISDIR(st.st_mode)}, owner.st_uid,
                                            owner.st_gid, write)) {
      unusable.push_back({path, S_ISDIR(st.st_mode)});
    }
  }
  return nsclient::service_account::no_access_warning(
      whose == reference ? "The service runs as the owner of " + whose + ", which" : whose + " belongs to another account, which", unusable,
      [&whose](const nsclient::service_account::created_path &p) { return service_repair_hint(p.path, whose, false); });
#endif
}

#ifdef USE_SSL
namespace {
// A probe that says "not there" rather than "could not look": boost clears the
// error for ENOENT, and ENOTDIR (a regular file where a folder was expected)
// is the same answer for our purposes - the path is not a folder we can use.
bool is_not_found(const boost::system::error_code &ec) {
  return !ec || ec == boost::system::errc::no_such_file_or_directory || ec == boost::system::errc::not_a_directory;
}

// What to do about a certificate folder this process cannot write. The
// validator runs from the install commands and again at module load, so the
// wording names the setting rather than a flag and the account rather than a
// shell: at load time there is no command to re-run and no --certificate.
const char *const unwritable_folder_hint =
    "No certificate was generated: give the account running this write access to that folder (run the install as root on a "
    "packaged install), or set the certificate path to a file in a folder it can write to.";

// What to do when the certificate could not even be looked at. Write access
// does not help here: the lookup fails on a folder along the path that this
// account cannot search, and only search (execute) access on it changes that.
const char *const untraversable_folder_hint =
    "No certificate was generated: give the account running this search (execute) access to every folder on that path, or "
    "set the certificate path to a file in a folder it can reach.";

// strerror() text is native, everything downstream of here is UTF-8.
std::string errno_text(const int error) { return utf8::utf8_from_native(std::strerror(error)); }

// Whether this process can create a file in `dir`. On POSIX access(2) answers
// for root too (it reports a read-only filesystem, and root passes the mode
// bits it would pass); on Windows _access only sees the read-only attribute, so
// a folder an ACL denies passes here and fails at the write, which then
// carries the OS reason.
bool can_write_to(const boost::filesystem::path &dir, std::string &reason) {
#ifdef WIN32
  const bool ok = ::_access(dir.string().c_str(), 2) == 0;
#else
  const bool ok = ::access(dir.string().c_str(), W_OK) == 0;
#endif
  if (!ok) reason = errno_text(errno);
  return ok;
}

// Create the missing levels of `dir` and record each one created.
//
// create_directories() honours the umask, and under `sudo` with `umask 0077`
// every level comes out 0700: a certificate handed to the service account then
// sits in a directory that account cannot traverse, which is the original
// "installed fine, never starts" symptom by another route. Each level we
// create is opened to traversal (0755 - the private key inside carries its
// own 0600), through a descriptor on the directory we just made rather than a
// path, since the parent can be a directory the service account writes to.
//
// Returns the reason the folder could not be created, or an empty string. A
// failure here is an ordinary outcome of `nscp web install` run from an
// unprivileged shell against a packaged layout (the folder sits under
// /usr/local/lib or /etc), so it is reported to the operator as such rather
// than thrown: a boost::filesystem::filesystem_error escaping from here used to
// land in the command's catch-all, which printed it as "Invalid command line"
// followed by the whole option list. A failure part-way removes the levels
// already made: a root-owned stub left behind would be "not ours" to a later
// run and never handed to the service account, which is the traversal problem
// above by another route.
std::string create_certificate_folder(const boost::filesystem::path &dir, std::vector<std::string> &created) {
  std::vector<boost::filesystem::path> missing;
  for (boost::filesystem::path level = dir; !level.empty(); level = level.parent_path()) {
    boost::system::error_code ec;
    if (boost::filesystem::exists(level, ec)) break;
    if (!is_not_found(ec)) return "Could not check the certificate folder " + level.string() + ": " + utf8::utf8_from_native(ec.message());
    missing.push_back(level);
  }
  for (auto level = missing.rbegin(); level != missing.rend(); ++level) {
    boost::system::error_code ec;
    const bool made = boost::filesystem::create_directory(*level, ec);
    if (ec) {
      for (auto made_before = created.rbegin(); made_before != created.rend(); ++made_before) {
        boost::system::error_code ignored;
        boost::filesystem::remove(*made_before, ignored);
      }
      created.clear();
      return "Could not create the certificate folder " + level->string() + ": " + utf8::utf8_from_native(ec.message());
    }
    if (!made) continue;  // appeared meanwhile: not ours
#ifndef WIN32
    const int fd = ::open(level->string().c_str(), O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
      struct stat st = {};
      if (::fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == ::geteuid()) ::fchmod(fd, S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
      ::close(fd);
    }
#endif
    created.push_back(level->string());
  }
  return "";
}
}  // namespace
#endif

void socket_helpers::check_certificate_expiry(const std::string &path, std::list<std::string> &list, const long warning_days) {
#ifdef USE_SSL
  if (path.empty()) return;
  boost::system::error_code probe;
  if (!boost::filesystem::is_regular_file(path, probe)) return;
  std::string error;
  const boost::optional<peer_certificate> details = certificate_file_details(path, error);
  if (!details || !details.value().expiry_days) return;
  const long days = details.value().expiry_days.value();
  if (days >= warning_days) return;
  std::string message = "WARNING: The certificate " + path;
  if (days < 0)
    message += " expired " + std::to_string(-days) + (days == -1 ? " day ago" : " days ago");
  else if (days == 0)
    message += " expires within a day";
  else
    message += " expires in " + std::to_string(days) + (days == 1 ? " day" : " days");
  message += ", and TLS clients that check it will refuse it once it has. ";
  if (details.value().is_ca)
    message += "It is a CA: replacing it means issuing new certificates to the clients it signed.";
  else if (is_generated_certificate(details.value()))
    message += "NSClient++ generated it; renew it, as an administrator, with: nscp nrpe make-cert --certificate \"" + path + "\" --renew-within " +
               std::to_string(warning_days) + " and restart the service. Clients that verify it (verify mode = peer-cert) need the new file.";
  else
    message += "Replace it with a new certificate from its issuer.";
  list.push_back(message);
#else
  static_cast<void>(path);
  static_cast<void>(list);
  static_cast<void>(warning_days);
#endif
}

void socket_helpers::validate_certificate(const std::string &certificate, std::list<std::string> &list) { validate_certificate(certificate, list, ""); }

void socket_helpers::validate_certificate(const std::string &certificate, std::list<std::string> &list, const std::string &owner_reference) {
#ifdef USE_SSL
  // Report the handoff of a file generated below. A failure is a warning with
  // the command that repairs it: the file is written and valid, but the
  // service will not be able to read it, and the symptom on the host is a
  // server that "was installed" and never comes up.
  const auto hand_over = [&list, &owner_reference](const std::string &path, const std::string &what) {
    if (owner_reference.empty()) return;
    std::string error;
    switch (adopt_file_owner(path, owner_reference, error)) {
      case owner_handoff::handed_over:
        list.emplace_back(what + " handed to the service account (" + service_account_name(owner_reference) + "): " + path);
        break;
      case owner_handoff::failed:
        list.emplace_back("WARNING: " + error + ". The service may not be able to read the " + what +
                          "; fix it with: " + service_repair_hint(path, owner_reference, false));
        break;
      case owner_handoff::not_needed:
        break;
    }
  };
  // What could not even be tried, said once for everything that was made.
  const auto warn_unusable = [&list, &owner_reference](const std::vector<std::string> &paths) {
    if (owner_reference.empty()) return;
    const std::string warning = service_access_warning(paths, owner_reference);
    if (!warning.empty()) list.emplace_back("WARNING: " + warning);
  };
  if (certificate.empty()) return;
  {
    // The error_code overload: a parent this process cannot even traverse
    // makes the throwing one raise, and that is the same "Permission denied"
    // this function exists to report in words.
    boost::system::error_code probe;
    if (boost::filesystem::is_regular_file(certificate, probe)) return;
    if (!is_not_found(probe)) {
      list.emplace_back("WARNING: Could not check the certificate " + certificate + ": " + utf8::utf8_from_native(probe.message()) + ". " +
                        untraversable_folder_hint);
      return;
    }
  }
  {
    // A bare file name lives in the working directory: an empty parent is
    // "." to every check below (access("") fails with ENOENT).
    boost::filesystem::path parent_path = boost::filesystem::path(certificate).parent_path();
    if (parent_path.empty()) parent_path = ".";
    std::vector<std::string> created;
    const std::string error = create_certificate_folder(parent_path, created);
    if (!error.empty()) {
      // Nothing can be generated into a folder that does not exist, so say
      // what is missing and what to do about it instead of letting
      // write_certs() fail on the same folder with a less helpful message.
      list.emplace_back("WARNING: " + error + ". " + unwritable_folder_hint);
      return;
    }
    if (!created.empty()) list.emplace_back("Creating certificate folder: " + parent_path.string());
    // The folder that is there already but not ours to write - the normal
    // state after a root install, or the MSI layout - gets the same answer as
    // one that could not be made, instead of a bare "Failed to write". Only
    // where something is about to be generated: an operator-named file that is
    // simply absent is "not found", and advising write access on a folder
    // nothing will be written to would be wrong - and repeated, since the NRPE
    // client validates on every query.
    const auto writable = [&list, &parent_path]() {
      std::string reason;
      if (can_write_to(parent_path, reason)) return true;
      list.emplace_back("WARNING: Cannot write to the certificate folder " + parent_path.string() + ": " + reason + ". " + unwritable_folder_hint);
      return false;
    };
    // A folder we created holds nothing shipped, so it goes to the service
    // account with the certificate - which can then also regenerate one there.
    // Strictly after the files are written: a folder handed over first is one
    // the service account can plant a `certificate.pem` symlink in while root
    // is about to write that name. And only when something was generated: with
    // an operator-chosen name nothing is, and the operator is about to drop
    // their own key into the folder, which is then not the service's to own.
    // Nor is a folder created for a CA (below), whose private key stays root's.
    const auto hand_over_created = [&created, &hand_over]() {
      for (const std::string &dir : created) hand_over(dir, "certificate folder");
    };
    if (boost::algorithm::ends_with(certificate, "/certificate.pem")) {
      if (!writable()) return;
      list.emplace_back("Certificate not found: " + certificate + " (generating a default certificate)");
      try {
        write_certs(certificate, false);
        hand_over(certificate, "certificate");
        hand_over_created();
        warn_unusable({certificate});
      } catch (const std::exception &e) {
        list.emplace_back(std::string("WARNING: ") + e.what() + ". No certificate was generated.");
      }
    } else if (boost::algorithm::ends_with(certificate, "/ca.pem")) {
      if (!writable()) return;
      list.emplace_back("CA not found: " + certificate + " (generating a default CA)");
      try {
        write_certs(certificate, true);
        list.emplace_back("CA private key written to: " + ca_key_path(certificate) + " (keep it, do not distribute it)");
        // Only the CA certificate is the service's to read (it verifies
        // clients against it). Nothing in the server reads the CA private key:
        // it is what mints client certificates that pass `verify mode =
        // peer-cert`, NRPE's only real authentication, so it stays root's -
        // as does a folder created here, so the service cannot replace or
        // unlink the key beside its certificate either.
        hand_over(certificate, "CA certificate");
        warn_unusable({certificate});
      } catch (const std::exception &e) {
        list.emplace_back(std::string("WARNING: ") + e.what() + ". No CA was generated.");
      }
    } else
      list.emplace_back("Certificate not found: " + certificate);
  }
#else
  static_cast<void>(owner_reference);
  list.emplace_back("SSL is not supported (not compiled with openssl)");
#endif
}

#ifdef USE_SSL
namespace {
// Render an X509_NAME (a subject or an issuer) as an RFC 2253 string.
std::string format_name_rfc2253(const X509_NAME *name) {
  std::string result;
  if (!name) return result;
  BIO *bio = BIO_new(BIO_s_mem());
  if (!bio) return result;
  // RFC 2253 (XN_FLAG_RFC2253) is the canonical, sortable, escape-safe
  // representation; structural specials (comma, plus, equals, leading
  // hash, leading/trailing space) are backslash-escaped. We clear
  // ASN1_STRFLGS_ESC_MSB so high-bit bytes pass through as raw UTF-8
  // instead of being hex-escaped (`\C3\A9`). RFC 2253 explicitly
  // allows UTF-8 in DN values; the hex-escape form would surprise
  // operators who paste DN strings from cert tooling, and any future
  // identity-map indirection comparing DNs as strings would mismatch
  // an issued-as-UTF-8 cert against an operator-typed handle.
  const unsigned long fmt = XN_FLAG_RFC2253 & ~ASN1_STRFLGS_ESC_MSB;
  if (X509_NAME_print_ex(bio, name, 0, fmt) > 0) {
    BUF_MEM *mem = nullptr;
    BIO_get_mem_ptr(bio, &mem);
    if (mem && mem->data && mem->length > 0) {
      result.assign(mem->data, mem->length);
    }
  }
  BIO_free(bio);
  return result;
}

// The commonName component of a DN, decoded to UTF-8, or empty when the DN
// carries none. Certificates have identified the host through subjectAltName
// since RFC 2818 was superseded, so a missing CN is ordinary, not an error.
std::string format_name_common_name(const X509_NAME *name) {
  if (!name) return {};
  // X509_NAME_get_index_by_NID / _get_entry take a non-const X509_NAME even
  // though they only read it; the const_cast is a header-signature concern.
  X509_NAME *mutable_name = const_cast<X509_NAME *>(name);
  const int index = X509_NAME_get_index_by_NID(mutable_name, NID_commonName, -1);
  if (index < 0) return {};
  const X509_NAME_ENTRY *entry = X509_NAME_get_entry(mutable_name, index);
  if (!entry) return {};
  ASN1_STRING *data = X509_NAME_ENTRY_get_data(const_cast<X509_NAME_ENTRY *>(entry));
  if (!data) return {};
  unsigned char *utf8 = nullptr;
  const int length = ASN1_STRING_to_UTF8(&utf8, data);
  if (length < 0 || utf8 == nullptr) return {};
  std::string result(reinterpret_cast<const char *>(utf8), static_cast<std::size_t>(length));
  OPENSSL_free(utf8);
  // A NUL inside the CN is the classic "www.good.com\0www.evil.com" trick:
  // a C-string consumer sees only the part before it. Nothing downstream here
  // is a C string, but a truncated-looking value in a check's output would
  // read as the attacker intends, so reject the whole component instead.
  if (result.find('\0') != std::string::npos) return {};
  return result;
}

// Render one subjectAltName entry the way `openssl x509 -text` prints it.
// Only dNSName and iPAddress produce a value - the other GENERAL_NAME forms
// (email, URI, directoryName, ...) are not what a reachability check asserts
// on, and rendering them would put unvalidated shapes into the keyword.
std::string format_general_name(const GENERAL_NAME *general_name) {
  if (!general_name) return {};
  if (general_name->type == GEN_DNS) {
    const ASN1_IA5STRING *dns = general_name->d.dNSName;
    if (!dns) return {};
    const unsigned char *data = ASN1_STRING_get0_data(dns);
    const int length = ASN1_STRING_length(dns);
    if (!data || length <= 0) return {};
    std::string value(reinterpret_cast<const char *>(data), static_cast<std::size_t>(length));
    // Same embedded-NUL trick as above, and here it is the one that actually
    // defeats name matching in naive clients. Drop the entry entirely.
    if (value.find('\0') != std::string::npos) return {};
    return "DNS:" + value;
  }
  if (general_name->type == GEN_IPADD) {
    const ASN1_OCTET_STRING *ip = general_name->d.iPAddress;
    if (!ip) return {};
    const unsigned char *data = ASN1_STRING_get0_data(ip);
    const int length = ASN1_STRING_length(ip);
    if (!data) return {};
    if (length == 4) {
      std::ostringstream os;
      os << "IP:" << static_cast<int>(data[0]) << "." << static_cast<int>(data[1]) << "." << static_cast<int>(data[2]) << "." << static_cast<int>(data[3]);
      return os.str();
    }
    if (length == 16) {
      boost::asio::ip::address_v6::bytes_type bytes;
      std::memcpy(bytes.data(), data, bytes.size());
      return "IP:" + boost::asio::ip::make_address_v6(bytes).to_string();
    }
    return {};
  }
  return {};
}
}  // namespace

std::string socket_helpers::format_subject_dn_rfc2253(void *x509) {
  if (!x509) return {};
  // X509_get_subject_name returns an internal pointer owned by the cert - do
  // NOT free it.
  return format_name_rfc2253(X509_get_subject_name(static_cast<X509 *>(x509)));
}

std::string socket_helpers::extract_peer_subject_dn(void *ssl) {
  if (!ssl) return {};
  const SSL *ssl_instance = static_cast<SSL *>(ssl);
  // SSL_get_peer_certificate bumps the refcount: the handle releases it.
  const std::unique_ptr<X509, decltype(&::X509_free)> cert(SSL_get_peer_certificate(ssl_instance), X509_free);
  if (!cert) return {};
  return format_subject_dn_rfc2253(cert.get());
}

std::string socket_helpers::escape_for_log(const std::string &value) {
  static const char *const hex = "0123456789abcdef";
  std::string result;
  const std::size_t limit = std::min(value.size(), max_peer_principal_length);
  for (std::size_t i = 0; i < limit; i++) {
    const auto uc = static_cast<unsigned char>(value[i]);
    if (uc < 0x20 || uc == 0x7F) {
      result += "\\x";
      result += hex[uc >> 4];
      result += hex[uc & 0x0F];
    } else {
      result += value[i];
    }
  }
  if (value.size() > limit) result += "...";
  return result;
}

bool socket_helpers::is_valid_peer_principal(const std::string &cn) {
  if (cn.empty() || cn.size() > max_peer_principal_length) return false;
  for (const char c : cn) {
    const auto uc = static_cast<unsigned char>(c);
    // Control characters (NUL, CR, LF, tab, ...) forge log lines; ':' and
    // '=' are the separators of the policy subject and of INI keys.
    if (uc < 0x20 || uc == 0x7F) return false;
    if (c == ':' || c == '=') return false;
  }
  return true;
}

std::string socket_helpers::format_subject_cn_only(void *x509) {
  if (!x509) return {};
  const auto *cert = static_cast<X509 *>(x509);
  const X509_NAME *subject = X509_get_subject_name(cert);
  if (!subject) return {};
  // Locate the LAST CN entry in the subject. RFC 5280 / standard
  // practice is to put the "most specific" CN last when there are
  // several, which matches what an operator expects when a cert has
  // an intermediate-style multi-CN structure (rare for monitoring,
  // but the convention is free). For the overwhelmingly common single-
  // CN cert, "last" and "first" are the same entry.
  int idx = -1;
  for (;;) {
    const int next = X509_NAME_get_index_by_NID(subject, NID_commonName, idx);
    if (next < 0) break;
    idx = next;
  }
  if (idx < 0) return {};
  const X509_NAME_ENTRY *entry = X509_NAME_get_entry(subject, idx);
  if (!entry) return {};
  const ASN1_STRING *data = X509_NAME_ENTRY_get_data(entry);
  if (!data) return {};
  // ASN1_STRING_to_UTF8 mallocs a NUL-terminated UTF-8 buffer; we own
  // it and must OPENSSL_free it.
  unsigned char *utf8 = nullptr;
  const int len = ASN1_STRING_to_UTF8(&utf8, data);
  if (len < 0 || !utf8) return {};
  std::string result(reinterpret_cast<const char *>(utf8), static_cast<std::size_t>(len));
  OPENSSL_free(utf8);
  return result;
}

std::string socket_helpers::extract_peer_subject_cn(void *ssl) {
  if (!ssl) return {};
  const SSL *ssl_instance = static_cast<SSL *>(ssl);
  const std::unique_ptr<X509, decltype(&::X509_free)> cert(SSL_get_peer_certificate(ssl_instance), X509_free);
  if (!cert) return {};
  return format_subject_cn_only(cert.get());
}
#endif

std::list<std::string> socket_helpers::connection_info::validate_expiry() const {
  std::list<std::string> list;
  if (!ssl.enabled) return list;
  check_certificate_expiry(ssl.certificate, list);
#ifdef USE_SSL
  bool uses_ca = true;
  try {
    uses_ca = verifies_peer();
  } catch (const socket_exception &) {
  }
  if (uses_ca) check_certificate_expiry(ssl.ca_path, list);
#endif
  return list;
}

std::list<std::string> socket_helpers::connection_info::validate_ssl() const {
  std::list<std::string> list;
  if (!ssl.enabled) return list;
#ifndef USE_SSL
  list.push_back("SSL is not supported (not compiled with openssl)");
#endif

#ifdef USE_SSL
  validate_certificate(ssl.certificate, list);
  // The CA is what the peer's certificate is verified against, so only a
  // connection that verifies the peer uses it. The default `ca` names
  // ${certificate-path}/ca.pem whatever the verify mode, and with the default
  // `verify mode = none` generating it there meant a warning at every start
  // on a Linux package (the service cannot write that folder) - and, where it
  // can, an unused CA private key left on disk. A verify mode that does not
  // parse is checked as before: the listener refuses it on its own.
  bool uses_ca = true;
  try {
    uses_ca = verifies_peer();
  } catch (const socket_exception &) {
  }
  if (uses_ca) validate_certificate(ssl.ca_path, list);
  // error_code overloads: an untraversable parent must not throw out of
  // module load, which is where this runs.
  boost::system::error_code probe;
  if (!ssl.certificate_key.empty() && !boost::filesystem::is_regular_file(ssl.certificate_key, probe))
    list.push_back("Certificate key not found: " + ssl.certificate_key);
  if (!ssl.dh_key.empty() && !boost::filesystem::is_regular_file(ssl.dh_key, probe)) list.push_back("DH key not found: " + ssl.dh_key);
#endif
  return list;
}

#ifdef USE_SSL
bool socket_helpers::connection_info::verifies_peer() const { return (ssl.get_verify_mode() & boost::asio::ssl::context_base::verify_peer) != 0; }
#endif

long socket_helpers::connection_info::get_ctx_opts() const {
  long opts = 0;
#ifdef USE_SSL
  opts |= ssl.get_ctx_opts();
#endif
  return opts;
}

bool socket_helpers::client_verify_mode_disables_verification(const std::string &verify_mode) {
  // Token-for-token mirror of verify_mode_parser above, down to the splitter it
  // uses (neither trims whitespace, and the split of "" yields no tokens at
  // all, so an unset verify mode parses to verify_none). It cannot simply call
  // the parser: that one lives under USE_SSL and this has to answer in a build
  // without OpenSSL too. VerifyModeMirror in socket_helpers_test.cpp holds the
  // two in step.
  //
  // Only these three tokens set boost::asio::ssl::verify_peer, and without it
  // the remaining flags do nothing - the handshake accepts whatever certificate
  // the peer presents. Anything the parser does NOT accept makes it throw
  // instead of building a mode, so no connection is established at all: that is
  // a configuration error the connection attempt reports on its own, not an
  // unverified submission, and claiming "verification disabled" for it would be
  // misleading.
  bool verifies_peer = false;
  for (const std::string &key : str::utils::split_lst(verify_mode, std::string(","))) {
    if (key == "peer" || key == "certificate" || key == "peer-cert") {
      verifies_peer = true;
    } else if (key != "none" && key != "fail-if-no-cert" && key != "fail-if-no-peer-cert" && key != "client-certificate") {
      return false;
    }
  }
  return !verifies_peer;
}

void socket_helpers::io::set_result(boost::optional<boost::system::error_code> *a, const boost::system::error_code &b) {
  if (!b) {
    a->reset(b);
  }
}
#ifdef USE_SSL
void socket_helpers::connection_info::ssl_opts::configure_ssl_context(boost::asio::ssl::context &context, std::list<std::string> &errors,
                                                                      std::list<std::string> *caller_safe_errors) const {
  boost::system::error_code er;
  // `detail` names the path and the OpenSSL reason and is for the log; `safe`
  // says only which part of the TLS configuration failed and is what a caller
  // may be told. Reporting the reason for a caller-supplied path turns a
  // submission into a file-existence oracle over the whole filesystem.
  const auto fail = [&errors, caller_safe_errors](const std::string &detail, const std::string &safe) {
    errors.push_back(detail);
    if (caller_safe_errors != nullptr) caller_safe_errors->push_back(safe);
  };
  if (!certificate.empty() && certificate != "none") {
    context.use_certificate_chain_file(certificate, er);
    if (er) fail("Failed to load certificate " + certificate + ": " + utf8::utf8_from_native(er.message()), "Failed to load the configured certificate");
    if (!certificate_key.empty() && certificate_key != "none") {
      context.use_private_key_file(certificate_key, get_certificate_key_format(), er);
      if (er)
        fail("Failed to load certificate key " + certificate_key + ": " + utf8::utf8_from_native(er.message()),
             "Failed to load the configured certificate key");
    } else {
      context.use_private_key_file(certificate, get_certificate_key_format(), er);
      if (er)
        fail("Failed to load certificate (as key) " + certificate + ": " + utf8::utf8_from_native(er.message()),
             "Failed to load the configured certificate key");
    }
  }
  context.set_verify_mode(get_verify_mode(), er);
  if (er) fail("Failed to set verify mode: " + utf8::utf8_from_native(er.message()), "Failed to set the TLS verify mode");
  if (SSL_CTX_set_min_proto_version(context.native_handle(), get_tls_min_version()) == 0) {
    fail("Failed to set min tls version", "Failed to set the minimum TLS version");
  }
  if (SSL_CTX_set_max_proto_version(context.native_handle(), get_tls_max_version()) == 0) {
    fail("Failed to set max tls version", "Failed to set the maximum TLS version");
  }
  if (!allowed_ciphers.empty()) {
    ::ERR_clear_error();
    if (SSL_CTX_set_cipher_list(context.native_handle(), allowed_ciphers.c_str()) == 0) {
      fail("Failed to set ciphers " + allowed_ciphers + ": " + utf8::utf8_from_native(ERR_reason_error_string(ERR_get_error())),
           "Failed to set the allowed TLS ciphers");
    }
  }
  if (!dh_key.empty() && dh_key != "none") {
    context.use_tmp_dh_file(dh_key, er);
    if (er) fail("Failed to set dh file " + dh_key + ": " + utf8::utf8_from_native(er.message()), "Failed to load the configured DH parameters");
  }

  // A missing CA is only an error where it is used: without verify_peer
  // nothing is checked against it (see validate_ssl). One that is there is
  // still loaded, and still reported when it does not load. "Not there" is
  // the only answer that skips it: a probe that could not look (a folder this
  // process cannot traverse) is a CA that does not load, so the load is
  // attempted and says why.
  const bool verifies = (get_verify_mode() & boost::asio::ssl::context_base::verify_peer) != 0;
  boost::system::error_code probe;
  const bool absent = !boost::filesystem::exists(ca_path, probe) && is_not_found(probe);
  if (!ca_path.empty() && (verifies || !absent)) {
    context.load_verify_file(ca_path, er);
    if (er) fail("Failed to load CA " + ca_path + ": " + utf8::utf8_from_native(er.message()), "Failed to load the configured CA bundle");
  }
  if (debug_verify) {
    context.set_verify_callback([](const bool preverified, boost::asio::ssl::verify_context &v_ctx) -> bool {
      char subject_name[256] = {};
      const X509 *cert = X509_STORE_CTX_get_current_cert(v_ctx.native_handle());
      X509_NAME_oneline(X509_get_subject_name(cert), subject_name, sizeof(subject_name) - 1);
      const int error_code = X509_STORE_CTX_get_error(v_ctx.native_handle());
      std::cout << "Verifying: " << subject_name << std::endl;
      std::cout << "  Preverified: " << (preverified ? "Yes" : "No") << std::endl;
      std::cout << "  Error: " << X509_verify_cert_error_string(error_code) << std::endl;
      return preverified;
    });
  }
}

boost::asio::ssl::context::verify_mode socket_helpers::connection_info::ssl_opts::get_verify_mode() const {
  boost::asio::ssl::context::verify_mode mode = boost::asio::ssl::context_base::verify_none;
  for (const std::string &raw : str::utils::split_lst(verify_mode, std::string(","))) {
    const std::string key = boost::algorithm::trim_copy(raw);
    // A trailing comma or a stray blank between two commas is punctuation, not
    // a token; rejecting it would refuse a listener over a typo that changes
    // nothing.
    if (key.empty()) continue;
    if (key == "client-once")
      mode |= boost::asio::ssl::context_base::verify_client_once;
    else if (key == "none")
      mode |= boost::asio::ssl::context_base::verify_none;
    else if (key == "peer" || key == "certificate")
      mode |= boost::asio::ssl::context_base::verify_peer;
    // `fail-if-no-peer-cert` is the spelling the permissions guide, the
    // `client identity source` help text and OpenSSL itself use, and it was
    // silently dropped here: the listener then asked for a client certificate
    // and completed the handshake when none arrived, so an operator who
    // believed mutual TLS was on was running an IP filter. Both spellings, and
    // the client parser's `client-certificate`, mean the same bit.
    else if (key == "fail-if-no-cert" || key == "fail-if-no-peer-cert" || key == "client-certificate")
      mode |= boost::asio::ssl::context_base::verify_fail_if_no_peer_cert;
    else if (key == "peer-cert") {
      mode |= boost::asio::ssl::context_base::verify_peer;
      mode |= boost::asio::ssl::context_base::verify_fail_if_no_peer_cert;
    }
    // "workarounds" and "single" are advertised under `verify mode` too, but
    // they are SSL *context* options, not verify bits: OR-ing them into the
    // value handed to SSL_CTX_set_verify only fed it flags it ignores. None
    // of the verify bits (0x1 peer, 0x2 fail-if-no-peer-cert, 0x4
    // client-once) is set in SSL_OP_ALL (0x80000850 on OpenSSL 1.1+) or in
    // SSL_OP_SINGLE_DH_USE (0x0 since 1.1), so verification was never
    // silently turned on or off - but this is the same mask
    // `client identity source = cn` gates on, so it is worth keeping exact.
    // get_ctx_opts() honours them instead, where they take effect.
    else if (key == "workarounds" || key == "single") {
      // Accepted here, applied in get_ctx_opts().
    } else {
      // Anything else is a typo, and a typo used to degrade the listener in
      // the direction of accepting more: `peer,fail-if-no-peer-cert` resolved
      // to bare `verify_peer`. Refuse instead, so the mistake is a listener
      // that does not start rather than one that does not verify. The message
      // carries the offending token because the whole string is often long.
      throw socket_exception("Invalid tls verify mode: " + key +
                             " (valid: none, peer (or certificate), fail-if-no-cert (or fail-if-no-peer-cert, client-certificate), peer-cert, client-once, "
                             "workarounds, single)");
    }
  }
  return mode;
}

// The table of `tls version` spellings now lives in <net/tls_versions.hpp>, so
// the beast web backend - which cannot link this library - resolves the
// setting from the same list instead of its own copy. Drifting apart is
// exactly what left documented spellings rejected as "Invalid tls version"
// (which for an NRPE listener surfaces as "listener failed to start").
namespace {
using tls_versions::lookup;
}  // namespace

long socket_helpers::connection_info::ssl_opts::get_tls_min_version() const {
  std::string tmp = boost::algorithm::to_lower_copy(tls_version);
  str::utils::replace(tmp, "+", "");
  // "any" is the spelling tls_method_parser accepts for "no pin and no
  // floor"; 0 is OpenSSL's "no minimum". Without it the two disagreed and
  // `tls version = any` failed the listener at get_tls_min_version().
  if (tmp == "any") {
    return 0;
  }
  long version = 0;
  if (!lookup(tmp, version)) {
    throw socket_exception("Invalid tls version: " + tmp);
  }
  return version;
}

long socket_helpers::connection_info::ssl_opts::get_tls_max_version() const {
  const std::string tmp = boost::algorithm::to_lower_copy(tls_version);
  // A trailing '+' means "this version or later", so the ceiling is the
  // highest version we support whatever floor was named. Unlike its `min`
  // counterpart this never stripped the '+', it only listed the '+' forms
  // literally - and the list left out tlsv1.0+/tls1.0+/1.0+ and
  // tlsv1.3+/tls1.3+/1.3+, which are documented spellings. Those threw
  // "Invalid tls version", surfacing for NRPE as "listener failed to start".
  if (!tmp.empty() && tmp.back() == '+') {
    // Validate the floor so a typo ("1.4+") still fails loudly, exactly as
    // tls_method_parser does for the same input.
    static_cast<void>(get_tls_min_version());
    return TLS1_3_VERSION;
  }
  // "any" is documented alongside the numeric versions: no pin, no floor.
  if (tmp == "any") {
    return TLS1_3_VERSION;
  }
  long version = 0;
  if (!lookup(tmp, version)) {
    throw socket_exception("Invalid tls version: " + tmp);
  }
  return version;
}

boost::asio::ssl::context::file_format socket_helpers::connection_info::ssl_opts::get_certificate_format() const {
  if (certificate_format == "asn1") return boost::asio::ssl::context::asn1;
  return boost::asio::ssl::context::pem;
}

boost::asio::ssl::context::file_format socket_helpers::connection_info::ssl_opts::get_certificate_key_format() const {
  if (certificate_key_format == "asn1") return boost::asio::ssl::context::asn1;
  return boost::asio::ssl::context::pem;
}
long socket_helpers::connection_info::ssl_opts::get_ctx_opts() const {
  long opts = 0;
  // Two context options have always been documented under `verify mode`
  // rather than `ssl options` (see socket_settings_helper.hpp). Honour them
  // from there so an existing configuration keeps working - but as context
  // options, which is what they are.
  for (const std::string &raw : str::utils::split_lst(verify_mode, std::string(","))) {
    // Trimmed exactly as get_verify_mode() trims, so a spaced-out list does not
    // parse one way for the verify bits and another way for the context flags.
    const std::string key = boost::algorithm::trim_copy(raw);
    if (key == "workarounds") opts |= boost::asio::ssl::context::default_workarounds;
    if (key == "single") opts |= boost::asio::ssl::context::single_dh_use;
  }
  for (const std::string &key : str::utils::split_lst(ssl_options, std::string(","))) {
    if (key == "default-workarounds") opts |= boost::asio::ssl::context::default_workarounds;
    if (key == "no-sslv2") opts |= boost::asio::ssl::context::no_sslv2;
    if (key == "no-sslv3") opts |= boost::asio::ssl::context::no_sslv3;
    if (key == "no-tlsv1") opts |= boost::asio::ssl::context::no_tlsv1;
    if (key == "no-tlsv1_1") opts |= boost::asio::ssl::context::no_tlsv1_1;
    if (key == "no-tlsv1_2") opts |= boost::asio::ssl::context::no_tlsv1_2;
    if (key == "no-tlsv1_3") opts |= boost::asio::ssl::context::no_tlsv1_3;
    if (key == "single-dh-use") opts |= boost::asio::ssl::context::single_dh_use;
  }
  return opts;
}

void genkey_callback(int, int, void *) {
  // Ignored as we dont want to show progress...
}

int add_ext(X509 *cert, const int nid, const char *value) {
  std::string val(value);
  X509V3_CTX ctx;
  X509V3_set_ctx_nodb(&ctx);
  X509V3_set_ctx(&ctx, cert, cert, nullptr, nullptr, 0);
  X509_EXTENSION *ex = X509V3_EXT_conf_nid(nullptr, &ctx, nid, val.c_str());
  if (!ex) return 0;
  X509_add_ext(cert, ex, -1);
  X509_EXTENSION_free(ex);
  return 1;
}

using BIO_ptr = std::unique_ptr<BIO, decltype(&::BIO_free)>;
using EVP_PKEY_ptr = std::unique_ptr<EVP_PKEY, decltype(&::EVP_PKEY_free)>;
using X509_ptr = std::unique_ptr<X509, decltype(&::X509_free)>;
using BIGNUM_ptr = std::unique_ptr<BIGNUM, decltype(&::BN_free)>;
using X509_EXTENSION_ptr = std::unique_ptr<X509_EXTENSION, decltype(&::X509_EXTENSION_free)>;
using EVP_PKEY_CTX_ptr = std::unique_ptr<EVP_PKEY_CTX, decltype(&::EVP_PKEY_CTX_free)>;
using ASN1_INTEGER_ptr = std::unique_ptr<ASN1_INTEGER, decltype(&::ASN1_INTEGER_free)>;

std::string get_open_ssl_error() {
  std::stringstream ss;
  unsigned long err_code = ERR_get_error();
  while (err_code) {
    char err_buf[256];
    ERR_error_string_n(err_code, err_buf, sizeof(err_buf));
    ss << err_buf << std::endl;
    err_code = ERR_get_error();
  }
  return ss.str();
}

// Subject alternative names for a generated certificate.
//
// This used to be the constant "DNS:localhost,IP:127.0.0.1", which made a
// generated certificate unusable for anyone who turned peer verification on:
// ssl_connection::connect installs host_name_verification whenever
// verify_peer is set, so the certificate could only ever verify against
// localhost. Include the machine's own name (and the address a remote peer
// would see it as) so that `verify mode = peer` against a generated
// certificate is at least possible.
std::string build_subject_alt_name() {
  std::vector<std::string> names;
  // The SAN value is an OpenSSL config string, so only feed it characters
  // that cannot change its meaning - a host name is not attacker-controlled,
  // but it does come from the machine's configuration.
  const auto is_safe = [](const std::string &value) {
    if (value.empty()) return false;
    for (const char c : value) {
      // Spelled out rather than isalnum(): a host name is ASCII by
      // definition here, while isalnum() is locale-dependent (and would need
      // <cctype> plus the std:: qualification to be portable at all).
      const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
      if (!(alnum || c == '.' || c == '-' || c == '_')) return false;
    }
    return true;
  };
  try {
    const std::string host = ip::host_name();
    if (is_safe(host)) names.push_back("DNS:" + host);
    const std::string lower = boost::algorithm::to_lower_copy(host);
    if (lower != host && is_safe(lower)) names.push_back("DNS:" + lower);
  } catch (const std::exception &) {
    // No host name: the loopback entries below still make the certificate
    // usable for a local check.
  }
  for (const bool ipv6 : {false, true}) {
    const boost::optional<ip::address> address = discover_local_address(ipv6);
    if (address) names.push_back("IP:" + address.value().to_string());
  }
  names.emplace_back("DNS:localhost");
  names.emplace_back("IP:127.0.0.1");
  return boost::algorithm::join(names, ",");
}

void make_certificate(const X509_ptr &cert, EVP_PKEY_ptr &pkey, const std::string &common_name, const int bits, const int days, bool ca) {
  EVP_PKEY_CTX_ptr pctx(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
  if (!pctx) {
    throw socket_helpers::socket_exception("Failed to create EVP_PKEY_CTX: " + get_open_ssl_error());
  }
  if (EVP_PKEY_keygen_init(pctx.get()) <= 0) {
    throw socket_helpers::socket_exception("Failed to initialize keygen: " + get_open_ssl_error());
  }
  if (EVP_PKEY_CTX_set_rsa_keygen_bits(pctx.get(), bits) <= 0) {
    throw socket_helpers::socket_exception("Failed to set RSA keygen bits: " + get_open_ssl_error());
  }

  EVP_PKEY *pkey_raw = pkey.release();  // release ownership to keygen
  const auto ret = EVP_PKEY_keygen(pctx.get(), &pkey_raw);
  pkey.reset(pkey_raw);  // take ownership back
  if (ret <= 0) {
    throw socket_helpers::socket_exception("Failed to generate key: " + get_open_ssl_error());
  }

  if (X509_set_version(cert.get(), 2) == 0) {
    throw socket_helpers::socket_exception("Failed to set X509 version: " + get_open_ssl_error());
  }

  const BIGNUM_ptr bn(BN_new(), BN_free);
  if (!bn) {
    throw socket_helpers::socket_exception("Failed to create BIGNUM: " + get_open_ssl_error());
  }
  if (BN_rand(bn.get(), 128, -1, 0) == 0) {
    throw socket_helpers::socket_exception("Failed to generate random BIGNUM: " + get_open_ssl_error());
  }
  const ASN1_INTEGER_ptr serial_instance(ASN1_INTEGER_new(), ASN1_INTEGER_free);
  if (!serial_instance) {
    throw socket_helpers::socket_exception("Failed to create ASN1_INTEGER: " + get_open_ssl_error());
  }
  BN_to_ASN1_INTEGER(bn.get(), serial_instance.get());
  if (X509_set_serialNumber(cert.get(), serial_instance.get()) == 0) {
    throw socket_helpers::socket_exception("Failed to set serial number: " + get_open_ssl_error());
  }

  X509_gmtime_adj(X509_getm_notBefore(cert.get()), 0);
  // In days rather than X509_gmtime_adj's seconds: ten years of seconds is
  // within a 32-bit long, but not by the margin a --days option wants.
  if (X509_time_adj_ex(X509_getm_notAfter(cert.get()), days, 0, nullptr) == nullptr) {
    throw socket_helpers::socket_exception("Failed to set the expiry date: " + get_open_ssl_error());
  }

  if (X509_set_pubkey(cert.get(), pkey.get()) == 0) {
    throw socket_helpers::socket_exception("Failed to set public key: " + get_open_ssl_error());
  }

  X509_NAME *name = X509_get_subject_name(cert.get());
  if (!name) {
    throw socket_helpers::socket_exception("Failed to get subject name: " + get_open_ssl_error());
  }

  if (X509_NAME_add_entry_by_txt(name, "C", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("SE"), -1, -1, 0) == 0) {
    throw socket_helpers::socket_exception("Failed to add C: " + get_open_ssl_error());
  }
  if (X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("NSClient++"), -1, -1, 0) == 0) {
    throw socket_helpers::socket_exception("Failed to add O: " + get_open_ssl_error());
  }
  if (X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char *>(common_name.c_str()), -1, -1, 0) == 0) {
    throw socket_helpers::socket_exception("Failed to add CN: " + get_open_ssl_error());
  }

  if (X509_set_issuer_name(cert.get(), name) == 0) {
    throw socket_helpers::socket_exception("Failed to set issuer name: " + get_open_ssl_error());
  }

  add_ext(cert.get(), NID_subject_key_identifier, "hash");
  add_ext(cert.get(), NID_authority_key_identifier, "keyid:always,issuer");
  add_ext(cert.get(), NID_subject_alt_name, build_subject_alt_name().c_str());

  if (ca) {
    add_ext(cert.get(), NID_basic_constraints, "critical,CA:TRUE");
    add_ext(cert.get(), NID_key_usage, "critical,keyCertSign,cRLSign");
    add_ext(cert.get(), NID_netscape_cert_type, "sslCA");
  }

  if (X509_sign(cert.get(), pkey.get(), EVP_sha256()) == 0) {
    throw socket_helpers::socket_exception("Failed to sign certificate: " + get_open_ssl_error());
  }
}

#ifdef WIN32
// The SID of the account this process runs as, so a key we generate stays
// readable by the agent itself. docs/docs/setup/securing.md recommends a
// dedicated low-privilege service account, which is neither LOCAL SYSTEM nor
// an administrator - a DACL naming only those two would lock the agent out of
// the key it had just written.
namespace {
bool current_user_sid(std::vector<unsigned char> &storage, std::list<std::string> &errors) {
  HANDLE token = nullptr;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
    errors.emplace_back("OpenProcessToken failed: GetLastError=" + std::to_string(::GetLastError()));
    return false;
  }
  DWORD size = 0;
  ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  bool ok = false;
  if (size > 0) {
    std::vector<unsigned char> buffer(size, 0);
    if (::GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
      const auto *user = reinterpret_cast<const TOKEN_USER *>(buffer.data());
      const DWORD sid_size = ::GetLengthSid(user->User.Sid);
      storage.assign(sid_size, 0);
      ok = ::CopySid(sid_size, storage.data(), user->User.Sid) != 0;
    }
  }
  if (!ok) errors.emplace_back("GetTokenInformation(TokenUser) failed: GetLastError=" + std::to_string(::GetLastError()));
  ::CloseHandle(token);
  return ok;
}
}  // namespace

bool socket_helpers::restrict_to_owner(const std::string &path, const nsclient::service_account::identity &service, std::list<std::string> &errors) {
  // Well-known SIDs are built rather than parsed so a machine whose
  // Administrators group is named in another language still matches.
  std::vector<unsigned char> system_sid_bytes(SECURITY_MAX_SID_SIZE, 0);
  std::vector<unsigned char> admin_sid_bytes(SECURITY_MAX_SID_SIZE, 0);
  DWORD size = SECURITY_MAX_SID_SIZE;
  if (!::CreateWellKnownSid(WinLocalSystemSid, nullptr, system_sid_bytes.data(), &size)) {
    errors.emplace_back("CreateWellKnownSid(system) failed: GetLastError=" + std::to_string(::GetLastError()));
    return false;
  }
  size = SECURITY_MAX_SID_SIZE;
  if (!::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admin_sid_bytes.data(), &size)) {
    errors.emplace_back("CreateWellKnownSid(administrators) failed: GetLastError=" + std::to_string(::GetLastError()));
    return false;
  }
  // Duplicated harmlessly when the agent already runs as SYSTEM.
  std::vector<unsigned char> user_sid_bytes;
  if (!current_user_sid(user_sid_bytes, errors)) return false;

  // Whoever runs this is seldom the service: a key an administrator generates
  // is one a service with an account of its own could not load.
  nsclient::service_account::detail::local_ptr service_sid;
  const std::string service_sid_text = nsclient::service_account::extra_entry(service);
  if (!service_sid_text.empty()) {
    std::string error;
    if (!nsclient::service_account::detail::string_to_sid(service_sid_text, service_sid, error)) {
      errors.emplace_back(error);
      return false;
    }
    // Two entries that set the access of one account are one entry, the last:
    // the one it has as the caller is the wider.
    if (::EqualSid(service_sid.get(), user_sid_bytes.data())) service_sid.reset();
  }

  EXPLICIT_ACCESS_W access[4] = {};
  for (int i = 0; i < 4; i++) {
    access[i].grfAccessPermissions = GENERIC_ALL;
    access[i].grfAccessMode = SET_ACCESS;
    access[i].grfInheritance = NO_INHERITANCE;
    access[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access[i].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
  }
  access[0].Trustee.ptstrName = reinterpret_cast<LPWSTR>(system_sid_bytes.data());
  access[1].Trustee.ptstrName = reinterpret_cast<LPWSTR>(admin_sid_bytes.data());
  access[2].Trustee.ptstrName = reinterpret_cast<LPWSTR>(user_sid_bytes.data());
  access[2].Trustee.TrusteeType = TRUSTEE_IS_USER;
  access[3].grfAccessPermissions = nsclient::service_account::service_rights;
  access[3].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  access[3].Trustee.ptstrName = static_cast<LPWSTR>(service_sid.get());

  PACL raw_acl = nullptr;
  if (::SetEntriesInAclW(service_sid ? 4 : 3, access, nullptr, &raw_acl) != ERROR_SUCCESS) {
    errors.emplace_back("SetEntriesInAcl failed: GetLastError=" + std::to_string(::GetLastError()));
    return false;
  }

  // PROTECTED_DACL_SECURITY_INFORMATION is what breaks inheritance. Without
  // it the "Users: Read & Execute" a file under Program Files inherits
  // survives beside the ACEs above and the key stays world-readable.
  const std::wstring wide = utf8::cvt<std::wstring>(path);
  const DWORD result = ::SetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT,
                                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, raw_acl, nullptr);
  ::LocalFree(raw_acl);
  if (result != ERROR_SUCCESS) {
    errors.emplace_back("SetNamedSecurityInfo failed: error=" + std::to_string(result));
    return false;
  }
  return true;
}
#endif

namespace {
// Serialize an in-memory BIO and hand back its bytes.
std::string drain_bio(BIO *bio, const std::string &what) {
  const std::size_t size = BIO_ctrl_pending(bio);
  std::string result(size, '\0');
  if (size > 0 && BIO_read(bio, &result[0], static_cast<int>(size)) < 0) {
    throw socket_helpers::socket_exception("Failed to read serialized " + what);
  }
  return result;
}

// Write `content` into `file` and close it, reporting the reason of the step
// that failed. errno is taken right after the call that set it: a successful
// fclose() may leave anything in it, and a buffered write that fails only
// surfaces at the flush inside fclose().
void write_and_close(FILE *file, const std::string &content, const std::string &failure) {
  const std::size_t written = fwrite(content.data(), sizeof(char), content.size(), file);
  const int write_error = written == content.size() ? 0 : errno;
  const bool flushed = fclose(file) == 0;
  const int close_error = flushed ? 0 : errno;
  if (written != content.size()) throw socket_helpers::socket_exception(failure + ": " + errno_text(write_error));
  if (!flushed) throw socket_helpers::socket_exception(failure + ": " + errno_text(close_error));
}

// Write `content` to `path` so that only the account running the agent (and
// the local administrators) can read it back.
//
// The plain fopen(path, "wb") this replaces left the file at 0666 & ~umask -
// 0644 under a normal systemd unit - and what goes into it is an
// *unencrypted* PKCS#8 private key. Since a default NRPE server start
// generates the file when it is missing, every default install published its
// TLS key to every local account: enough to decrypt captured traffic or
// impersonate the agent.
//
// Written through a temporary file and renamed into place, because a failure
// part-way is not recoverable otherwise: validate_certificate only generates
// a certificate when the path is *not* a regular file, so a zero-byte or
// half-written certificate.pem would never be repaired and the listener would
// keep starting without a usable certificate until someone deleted it by
// hand. A rename preserves the mode (and, on Windows, the DACL) it was
// created with, and replaces any previous file atomically.
void write_secured(const std::string &path, const std::string &content, const bool service_reads) {
#ifdef WIN32
  // On Windows the mode bits do nothing; the DACL is what matters. Create the
  // file empty, lock it down, and only then write the key into it, so a
  // failure to restrict never leaves a readable key behind.
  FILE *file = nullptr;
#ifdef _MSC_VER
  if (fopen_s(&file, path.c_str(), "wb") != 0) file = nullptr;
#else
  file = fopen(path.c_str(), "wb");
#endif
  if (file == nullptr) throw socket_helpers::socket_exception("Failed to write " + path + ": " + errno_text(errno));
  fclose(file);

  std::list<std::string> errors;
  const nsclient::service_account::identity service =
      service_reads ? nsclient::service_account::resolve() : nsclient::service_account::identity::local_system();
  if (!socket_helpers::restrict_to_owner(path, service, errors)) {
    const std::string reason = errors.empty() ? std::string("unknown error") : errors.front();
    throw socket_helpers::socket_exception("Refusing to write an unprotected private key to " + path + ": " + reason);
  }
#ifdef _MSC_VER
  if (fopen_s(&file, path.c_str(), "wb") != 0) file = nullptr;
#else
  file = fopen(path.c_str(), "wb");
#endif
  if (file == nullptr) throw socket_helpers::socket_exception("Failed to write " + path + ": " + errno_text(errno));
#else
  static_cast<void>(service_reads);
  // O_EXCL: the temporary is ours alone, so nothing can pre-create it with a
  // mode or an owner of somebody else's choosing.
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
  if (fd < 0) throw socket_helpers::socket_exception("Failed to write " + path + ": " + errno_text(errno));
  FILE *file = ::fdopen(fd, "wb");
  if (file == nullptr) {
    ::close(fd);
    throw socket_helpers::socket_exception("Failed to write " + path + ": " + errno_text(errno));
  }
#endif
  write_and_close(file, content, "Failed to write " + path);
}

}  // namespace

void socket_helpers::write_private_file(const std::string &path, const std::string &content, const bool service_reads) {
  const boost::filesystem::path target(path);
  const boost::filesystem::path temporary = target.parent_path() / (target.filename().string() + ".new");
  boost::system::error_code ignored;
  boost::filesystem::remove(temporary, ignored);
  try {
    write_secured(temporary.string(), content, service_reads);
  } catch (...) {
    boost::filesystem::remove(temporary, ignored);
    throw;
  }
  boost::system::error_code ec;
  boost::filesystem::rename(temporary, target, ec);
  if (ec) {
    // A rename over an existing file is not universally atomic: Windows fails
    // it when the destination is read-only or held open by another process,
    // and settings_http.hpp works around the same thing the same way. Take
    // the target out of the way and retry - a regenerated certificate (`nscp
    // nrpe install --force`) is exactly the case that lands here, and leaving
    // the old key in place would silently keep the listener on the key we
    // just decided to replace.
    boost::filesystem::remove(target, ignored);
    boost::filesystem::rename(temporary, target, ec);
  }
  if (ec) {
    boost::filesystem::remove(temporary, ignored);
    throw socket_helpers::socket_exception("Failed to move " + temporary.string() + " into place: " + utf8::utf8_from_native(ec.message()));
  }
}

void socket_helpers::write_public_file(const std::string &path, const std::string &content) {
  FILE *file = nullptr;
#ifdef _MSC_VER
  if (fopen_s(&file, path.c_str(), "wb") != 0) file = nullptr;
#else
  file = fopen(path.c_str(), "wb");
#endif
  if (file == nullptr) throw socket_helpers::socket_exception("Failed to write certificate to " + path + ": " + errno_text(errno));
  write_and_close(file, content, "Failed to write certificate to " + path);
}

std::string socket_helpers::ca_key_path(const std::string &ca_certificate) {
  boost::filesystem::path path(ca_certificate);
  const std::string stem = path.stem().string();
  const std::string extension = path.extension().string();
  return (path.parent_path() / (stem + "-key" + extension)).string();
}

socket_helpers::generated_certificate socket_helpers::generate_self_signed(const std::string &common_name, const int bits, const int days, const bool ca) {
  const X509_ptr certificate_instance(X509_new(), X509_free);
  if (!certificate_instance) {
    throw socket_exception("Failed to create X509 object: " + get_open_ssl_error());
  }
  EVP_PKEY_ptr private_key_instance(EVP_PKEY_new(), EVP_PKEY_free);
  if (!private_key_instance) {
    throw socket_exception("Failed to create private key: " + get_open_ssl_error());
  }

  make_certificate(certificate_instance, private_key_instance, common_name, bits, days, ca);

  const BIO_ptr key_bio(BIO_new(BIO_s_mem()), BIO_free);
  if (!key_bio || !PEM_write_bio_PKCS8PrivateKey(key_bio.get(), private_key_instance.get(), nullptr, nullptr, 0, nullptr, nullptr)) {
    throw socket_exception("Failed to serialize the key: " + get_open_ssl_error());
  }
  const BIO_ptr cert_bio(BIO_new(BIO_s_mem()), BIO_free);
  if (!cert_bio || !PEM_write_bio_X509(cert_bio.get(), certificate_instance.get())) {
    throw socket_exception("Failed to serialize the certificate: " + get_open_ssl_error());
  }
  return generated_certificate{drain_bio(key_bio.get(), "key"), drain_bio(cert_bio.get(), "certificate")};
}

void socket_helpers::write_certs(const std::string &cert, const bool ca, const int days) {
  if (days < 1 || days > 36500) {
    throw socket_exception("A certificate's validity must be between 1 and 36500 days, not " + std::to_string(days));
  }
  const generated_certificate generated = generate_self_signed(generated_certificate_common_name, 2048, days, ca);
  const std::string &key_pem = generated.key_pem;
  const std::string &cert_pem = generated.cert_pem;

  if (ca) {
    // The CA file is the one `nscp nrpe install` tells the operator to hand
    // out ("the clients need to have a certificate issued from ..."), so it
    // must contain the certificate and nothing else. It used to carry the CA
    // *private key* as well: anyone who received it could mint client
    // certificates and walk straight through `verify mode = peer-cert`, which
    // is NRPE's only real authentication. The key goes to a private sibling
    // file so an operator can still issue certificates from it.
    write_private_file(ca_key_path(cert), key_pem, false);
    write_public_file(cert, cert_pem);
    return;
  }
  // The agent's own identity: asio loads the key from the certificate file
  // when `certificate key` is empty, so the two stay together - in a file
  // only we can read.
  write_private_file(cert, key_pem + cert_pem);
}

boost::asio::ssl::context_base::method socket_helpers::tls_method_parser(const std::string &tls_version) {
  const std::string tmp = boost::algorithm::to_lower_copy(tls_version);
  // A '+' form ("1.2+") means "this version or later". The version-pinned
  // methods (context::tlsv12, ...) pin BOTH the minimum and the maximum
  // protocol version, so returning one of them here silently excluded every
  // later version - "1.2+" negotiated TLS 1.2 only and never 1.3. The generic
  // method negotiates the highest mutually supported version; the floor is
  // applied separately via apply_tls_min_version() because a method cannot
  // carry it.
  if (!tmp.empty() && tmp.back() == '+') {
    // Validate the version part so a typo ("1.4+") still fails loudly here
    // rather than surfacing as a floor-less "any".
    tls_min_version_parser(tls_version);
    return boost::asio::ssl::context::tls;
  }
  // Documented alongside the numeric versions: no pin and no floor, accept
  // whatever both sides support.
  if (tmp == "any") {
    return boost::asio::ssl::context::tls;
  }
  if (tmp == "tlsv1.3" || tmp == "tls1.3" || tmp == "1.3") {
    return boost::asio::ssl::context::tlsv13;
  }
  if (tmp == "tlsv1.2" || tmp == "tls1.2" || tmp == "1.2") {
    return boost::asio::ssl::context::tlsv12;
  }
  if (tmp == "tlsv1.1" || tmp == "tls1.1" || tmp == "1.1") {
    return boost::asio::ssl::context::tlsv11;
  }
  if (tmp == "tlsv1.0" || tmp == "tls1.0" || tmp == "1.0") {
    return boost::asio::ssl::context::tlsv1;
  }
  if (tmp == "sslv3" || tmp == "ssl3") {
    return boost::asio::ssl::context::sslv23;
  }
  throw socket_exception("Invalid tls version: " + tmp);
}

long socket_helpers::tls_min_version_parser(const std::string &tls_version) {
  std::string tmp = boost::algorithm::to_lower_copy(tls_version);
  if (tmp.empty() || tmp.back() != '+') return 0;
  tmp.pop_back();
  // Through the shared table: this copy left `sslv3` out, so `tls version =
  // sslv3+` - which the settings description advertises alongside the other
  // '+' forms - threw here and took the listener down with it, the same
  // failure the '+' forms above were fixed for.
  long version = 0;
  if (!lookup(tmp, version)) {
    throw socket_exception("Invalid tls version: " + tls_version);
  }
  return version;
}

void socket_helpers::apply_tls_min_version(boost::asio::ssl::context &ctx, const std::string &tls_version) {
  const long min_version = tls_min_version_parser(tls_version);
  if (min_version == 0) return;
  if (SSL_CTX_set_min_proto_version(ctx.native_handle(), min_version) != 1) {
    throw socket_exception("Failed to set the minimum TLS version for: " + tls_version);
  }
}

boost::asio::ssl::verify_mode socket_helpers::verify_mode_parser(const std::string &verify_mode) {
  boost::asio::ssl::verify_mode mode = boost::asio::ssl::verify_none;
  for (const std::string &key : str::utils::split_lst(verify_mode, std::string(","))) {
    if (key == "none")
      mode |= boost::asio::ssl::verify_none;
    else if (key == "peer" || key == "certificate")
      mode |= boost::asio::ssl::verify_peer;
    else if (key == "fail-if-no-cert" || key == "fail-if-no-peer-cert" || key == "client-certificate")
      mode |= boost::asio::ssl::verify_fail_if_no_peer_cert;
    else if (key == "peer-cert") {
      mode |= boost::asio::ssl::verify_peer;
      mode |= boost::asio::ssl::verify_fail_if_no_peer_cert;
    } else
      throw socket_exception("Invalid tls verify mode: " + key);
  }
  return mode;
}

std::string socket_helpers::certificate_spki_sha256(X509 *cert) {
  if (cert == nullptr) return {};
  X509_PUBKEY *pubkey = X509_get_X509_PUBKEY(cert);
  if (pubkey == nullptr) return {};
  unsigned char *der = nullptr;
  const int len = i2d_X509_PUBKEY(pubkey, &der);
  if (len <= 0 || der == nullptr) return {};
  unsigned char digest[EVP_MAX_MD_SIZE] = {};
  unsigned int digest_len = 0;
  const int ok = EVP_Digest(der, static_cast<std::size_t>(len), digest, &digest_len, EVP_sha256(), nullptr);
  OPENSSL_free(der);
  if (ok != 1) return {};
  static const char *const hex = "0123456789abcdef";
  std::string out;
  out.reserve(static_cast<std::size_t>(digest_len) * 2);
  for (unsigned int i = 0; i < digest_len; i++) {
    out.push_back(hex[digest[i] >> 4]);
    out.push_back(hex[digest[i] & 0x0f]);
  }
  return out;
}

socket_helpers::pinned_certificate socket_helpers::parse_pinned_certificate(const std::string &pem) {
  pinned_certificate result;
  if (pem.empty()) {
    result.error = "empty";
    return result;
  }
  BIO *bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
  if (bio == nullptr) {
    result.error = "out of memory";
    return result;
  }
  X509 *cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
  BIO_free(bio);
  if (cert == nullptr) {
    result.error = "not a PEM certificate";
    return result;
  }
  result.spki_sha256 = certificate_spki_sha256(cert);
  // X509_check_ca returns non-zero for anything usable as an issuer, which is
  // exactly the case the pin cannot speak for: such a PEM says "trust whatever
  // this signed", so the name in the leaf is the only identity left to check.
  result.is_ca = X509_check_ca(cert) != 0;
  X509_free(cert);
  if (result.spki_sha256.empty()) {
    result.error = "could not digest the public key";
    return result;
  }
  result.valid = true;
  return result;
}

namespace {
// Whole days until a certificate's notAfter. The single definition of the
// value: both peer_certificate_expiry_days() and peer_certificate_details()
// go through here, so the two can never drift apart on the rounding.
//
// ASN1_TIME_diff splits the interval into whole days plus leftover seconds,
// both carrying the sign of the interval. We report whole days and drop the
// remainder, so a certificate with 23 hours left reads as 0 rather than
// rounding up to a reassuring 1.
//
// Dropping the remainder has to round DOWN, not toward zero. A certificate
// that expired three hours ago comes back as days=0, seconds=-10800: taking
// days as-is reports 0, which is indistinguishable from "23 hours left" and
// leaves an already-expired certificate looking merely urgent. Any threshold
// written the obvious way ("critical when < 0") would never fire during the
// first day of expiry. Flooring keeps the useful invariant that the value is
// negative if and only if the certificate has expired, and never reports more
// time than actually remains.
//
// none when notAfter cannot be read at all. That is NOT a day count of 0: a
// caller that stored 0 would make `critical when < 1` fire on a certificate
// whose date simply failed to parse.
boost::optional<long> certificate_expiry_days(const X509 *cert) {
  if (cert == nullptr) return boost::none;
  int days = 0;
  int seconds = 0;
  if (ASN1_TIME_diff(&days, &seconds, nullptr, X509_get0_notAfter(cert)) != 1) return boost::none;
  if (seconds < 0) days -= 1;
  return static_cast<long>(days);
}
}  // namespace

boost::optional<long> socket_helpers::peer_certificate_expiry_days(SSL *ssl) {
  if (ssl == nullptr) return boost::none;
  X509 *cert = SSL_get_peer_certificate(ssl);
  if (cert == nullptr) return boost::none;
  const boost::optional<long> expiry = certificate_expiry_days(cert);
  X509_free(cert);
  return expiry;
}

boost::optional<socket_helpers::peer_certificate> socket_helpers::certificate_details(const X509 *certificate) {
  if (certificate == nullptr) return boost::none;
  // The OpenSSL accessors below take a non-const X509* but do not modify it;
  // taking the parameter as const keeps callers (the verify callback, which is
  // handed a borrowed certificate) from assuming ownership is transferred.
  X509 *cert = const_cast<X509 *>(certificate);

  peer_certificate info;

  // Stays optional: an unreadable notAfter is not a day count, and collapsing
  // it to a number would make an expiry threshold fire on a parse failure.
  info.expiry_days = certificate_expiry_days(cert);

  const X509_NAME *subject = X509_get_subject_name(cert);
  const X509_NAME *issuer = X509_get_issuer_name(cert);
  info.subject = format_name_rfc2253(subject);
  info.issuer = format_name_rfc2253(issuer);
  info.subject_cn = format_name_common_name(subject);
  info.issuer_cn = format_name_common_name(issuer);
  // Compare the DNs structurally rather than as the strings above: X509_NAME_cmp
  // is the canonical comparison, and two DNs that render identically are not
  // necessarily equal (nor the reverse).
  info.self_signed = subject != nullptr && issuer != nullptr && X509_NAME_cmp(subject, issuer) == 0;
  info.is_ca = (X509_get_extension_flags(cert) & EXFLAG_CA) != 0;

  auto *names = static_cast<GENERAL_NAMES *>(X509_get_ext_d2i(cert, NID_subject_alt_name, nullptr, nullptr));
  if (names != nullptr) {
    const int count = sk_GENERAL_NAME_num(names);
    for (int i = 0; i < count; i++) {
      const std::string rendered = format_general_name(sk_GENERAL_NAME_value(names, i));
      if (!rendered.empty()) info.sans.push_back(rendered);
    }
    GENERAL_NAMES_free(names);
  }

  return info;
}

boost::optional<socket_helpers::peer_certificate> socket_helpers::peer_certificate_details(SSL *ssl) {
  if (ssl == nullptr) return boost::none;
  // SSL_get_peer_certificate bumps the refcount; we own this pointer and must
  // free it on every return path.
  X509 *cert = SSL_get_peer_certificate(ssl);
  if (cert == nullptr) return boost::none;
  const boost::optional<peer_certificate> info = certificate_details(cert);
  X509_free(cert);
  return info;
}

boost::optional<socket_helpers::peer_certificate> socket_helpers::certificate_file_details(const std::string &path, std::string &error) {
  std::ifstream in(path.c_str(), std::ios::binary);
  if (!in) {
    error = "could not open " + path;
    return boost::none;
  }
  const std::string pem((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const BIO_ptr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
  if (!bio) {
    error = "out of memory";
    return boost::none;
  }
  // PEM_read_bio_X509 skips the blocks that are not a certificate, so the
  // private key write_certs() puts first in the file is passed over.
  X509 *cert = PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr);
  if (cert == nullptr) {
    error = path + " holds no PEM certificate";
    return boost::none;
  }
  const boost::optional<peer_certificate> details = certificate_details(cert);
  X509_free(cert);
  if (!details) error = "could not read the certificate in " + path;
  return details;
}

bool socket_helpers::is_generated_certificate(const peer_certificate &details) {
  if (!details.self_signed || details.subject_cn != generated_certificate_common_name) return false;
  // The subject is RFC 2253, most specific first, and escapes the `+`:
  // "CN=generated-certificate,O=NSClient\+\+,C=SE". No value in it contains a
  // comma, so a plain split finds the components.
  std::vector<std::string> parts;
  boost::algorithm::split(parts, details.subject, boost::algorithm::is_any_of(","));
  return std::find(parts.begin(), parts.end(), "O=NSClient\\+\\+") != parts.end();
}

std::string socket_helpers::peer_verify_result(SSL *ssl) {
  if (ssl == nullptr) return {};
  const long result = SSL_get_verify_result(ssl);
  const char *text = X509_verify_cert_error_string(result);
  if (text == nullptr) return "verify error " + str::xtos(result);
  return text;
}

bool socket_helpers::peer_verify_ok(SSL *ssl) {
  if (ssl == nullptr) return true;
  return SSL_get_verify_result(ssl) == X509_V_OK;
}

void socket_helpers::load_verify_location(boost::asio::ssl::context &ctx, const std::string &ca) {
  if (ca.empty() || ca == "none") return;
  boost::system::error_code ec;
  // A directory is the -CApath layout (hashed symlinks), which is what every
  // distribution ships as /etc/ssl/certs; a file is a concatenated PEM bundle.
  // is_directory()'s error_code overload cannot throw, and a path that does not
  // exist falls through to load_verify_file() so the error names the file.
  const bool directory = boost::filesystem::is_directory(ca, ec) && !ec;
  try {
    if (directory)
      ctx.add_verify_path(ca);
    else
      ctx.load_verify_file(ca);
  } catch (const std::exception &e) {
    // The path and the OpenSSL reason go in the log-only detail: `ca=` is a
    // request option on several clients, so echoing "No such file",
    // "Permission denied" or "no start line" back to the caller turns a
    // submission into a file-existence oracle over the whole filesystem, with
    // the agent's privileges.
    throw socket_exception("Failed to load the CA bundle for this connection (see the agent log for the reason)", "Failed to load CA " + ca + ": " + e.what());
  }
}

#endif
