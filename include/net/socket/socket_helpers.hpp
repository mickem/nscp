// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/asio.hpp>
#include <boost/optional.hpp>
#include <chrono>
#include <memory>
#include <net/dll_defines.hpp>
#include <net/socket/allowed_hosts.hpp>
#include <nscp/service_account.hpp>
#include <str/xtos.hpp>
#ifdef USE_SSL
#include <boost/asio/ssl.hpp>
#include <boost/asio/ssl/context.hpp>
#endif

#include <list>
#include <string>
#include <utility>
#include <vector>

namespace socket_helpers {

// Everything a certificate check reports about the peer's certificate, read
// once straight after the handshake. Gathered in one struct because each field
// costs another trip through the X509 and the caller wants all of them.
//
// Declared outside the USE_SSL guard because it is plain data: the socket
// abstractions that hand it out are compiled with and without OpenSSL, and a
// build without it simply never fills one in.
struct peer_certificate {
  // Whole days until notAfter, negative once expired. Same value and same
  // flooring as peer_certificate_expiry_days(), which shares its implementation.
  // none when notAfter could not be read - a certificate whose date does not
  // parse has no day count, and must not be reported as 0.
  boost::optional<long> expiry_days;
  // Subject and issuer as RFC 2253 strings, e.g. `CN=www.example.com,O=Acme`.
  std::string subject;
  std::string issuer;
  // The commonName component of each, or empty when the DN carries none.
  // Modern certificates identify the host through SANs, so an empty
  // subject_cn is normal and not an error.
  std::string subject_cn;
  std::string issuer_cn;
  // subjectAltName entries, rendered as the `DNS:`/`IP:` forms openssl prints.
  // Only dNSName and iPAddress are kept: they are the two a monitoring check
  // can assert on.
  std::list<std::string> sans;
  // Subject equals issuer. A self-signed certificate is not necessarily a
  // problem (an internal CA root is one), which is why this is reported rather
  // than judged.
  bool self_signed = false;
  // The certificate may sign others (basicConstraints CA:TRUE). A CA is not a
  // listener's identity: replacing one invalidates every certificate it issued.
  bool is_ca = false;
};

#ifdef USE_SSL
// How long a certificate NSClient++ generates for itself is valid, in days:
// ten years. It is self-signed, so nothing vouches for it but the file itself;
// a client that checks it (`verify mode = peer-cert`) trusts exactly that
// certificate, and any replacement - early or on expiry - has to be copied to
// every such client. An expiry date therefore buys little here and costs an
// outage when it passes unnoticed, which is what the one-year default did
// (#1645). `nscp nrpe make-cert --days` picks another period.
constexpr int default_certificate_days = 3650;

// The common name of a certificate write_certs() generates. With the
// `O=NSClient++` and the self-signature it is how renewal tells a certificate
// NSClient++ made from one the operator installed (is_generated_certificate).
constexpr const char* generated_certificate_common_name = "generated-certificate";

// Generate a self-signed certificate and write it to `cert`.
//
// For `ca == false` this is the agent's own identity: the unencrypted private
// key and the certificate go into the one file (asio loads both from it when
// `certificate key` is empty), created so that only the account running the
// agent can read it.
//
// For `ca == true` the certificate goes to `cert` - the file operators hand
// out to clients - and the CA private key to ca_key_path(cert) beside it,
// again readable only by us. Distributing the CA key would let any recipient
// mint client certificates and walk through `verify mode = peer-cert`.
//
// Valid for `days` from now (default_certificate_days unless the caller says
// otherwise). Throws socket_exception, also for `days` outside 1..36500.
NSCP_NET_EXPORT void write_certs(const std::string& cert, bool ca, int days = default_certificate_days);

// Where write_certs() puts the private key belonging to a CA certificate:
// the same directory and extension with a "-key" suffix on the stem, so
// `.../ca.pem` becomes `.../ca-key.pem`.
NSCP_NET_EXPORT std::string ca_key_path(const std::string& ca_certificate);

// A generated key and its self-signed certificate, both PEM (the key as
// unencrypted PKCS#8).
struct generated_certificate {
  std::string key_pem;
  std::string cert_pem;
};

// Generate an RSA key of `bits` and a self-signed certificate for it, valid
// for `days`, with subject `C=SE, O=NSClient++, CN=<common_name>` and the
// host's names and addresses as subjectAltName. `ca` adds the CA:TRUE basic
// constraint and CA key usage. Nothing is written to disk: write_certs() is
// the variant that stores the result the way the TLS listeners expect it.
// Throws socket_exception.
NSCP_NET_EXPORT generated_certificate generate_self_signed(const std::string& common_name, int bits, int days, bool ca);

// Write `content` - a private key - so that only the account running the
// agent (and the local administrators) can read it: mode 0600 on POSIX, an
// owner-only DACL on Windows, applied before a byte of the key is written.
// Goes through a temporary file renamed into place, so a failure part-way
// never leaves a truncated file behind. Throws socket_exception.
//
// On Windows the account the service runs as can read it too, since whoever
// runs this is usually somebody else; `service_reads` is false for a key that
// is not the service's to read. On Unix adopt_file_owner() is what hands the
// file over.
NSCP_NET_EXPORT void write_private_file(const std::string& path, const std::string& content, bool service_reads = true);

// Write `content` - a certificate, nothing secret - with the default mode.
// Throws socket_exception.
NSCP_NET_EXPORT void write_public_file(const std::string& path, const std::string& content);

#ifdef WIN32
// Lock a file down to LOCAL SYSTEM, the local Administrators group, the
// account running this and `service` (when that is an account of its own),
// breaking inheritance so a permissive parent (Program Files grants
// `Users: Read & Execute`) cannot leave a private key world-readable.
// Mirrors nsclient::windows_acl::protect_directory, which is not linked into
// the modules that generate certificates.
NSCP_NET_EXPORT bool restrict_to_owner(const std::string& path, const nsclient::service_account::identity& service, std::list<std::string>& errors);
#endif
// Extract the peer certificate's Subject DN from an established SSL
// session and format it as an RFC 2253 string (e.g.
// `CN=icinga-master,O=Acme,C=US`). Returns an empty string when there is
// no peer cert (one-way TLS), the formatter fails, or `ssl` is null.
// Used by ssl_connection after the handshake to surface the verified
// caller identity to higher-level protocol handlers (NRPEServer, ...).
//
// IMPORTANT: only call after `verify_mode` includes `peer` *and*
// `fail-if-no-peer-cert` with a `ca path` pointing at the trusted
// issuer. Otherwise the returned DN is attacker-supplied and must NOT
// be used for authorization decisions.
NSCP_NET_EXPORT std::string extract_peer_subject_dn(void* ssl);

// Whether a peer certificate's CN is usable as a policy principal.
//
// The CN reaches permissions::make_subject as `NRPEServer:<cn>` and the log
// verbatim. It is a subject rather than a pattern, so it cannot inject a
// glob, and the CA that issued it is operator-controlled - but a CN carrying
// a NUL, a newline, a tab, a `:` or a `=` would still split an INI-shaped
// key or forge a line break in the log. Those are rejected (the connection
// then simply has no identity); everything else, including UTF-8, a space
// and a wildcard CN like `*.example.com`, is left alone. `max_length` bounds
// what ends up in a log line.
NSCP_NET_EXPORT bool is_valid_peer_principal(const std::string& cn);
constexpr std::size_t max_peer_principal_length = 255;

// A rejected CN rendered safe to put in a log line: the characters that got
// it rejected are exactly the ones that must not reach the log unescaped, so
// each is replaced by \xNN and the result is truncated. Without this a
// rejected CN is invisible and the resulting drop to a bare policy subject
// cannot be diagnosed.
NSCP_NET_EXPORT std::string escape_for_log(const std::string& value);

// Format an X509 certificate's Subject as an RFC 2253 DN string.
// Exposed for unit testing (so tests can construct an X509 in memory
// without standing up a TLS session) and for callers that already
// have an X509 in hand. Returns empty when `x509` is null or when the
// underlying X509_NAME_print_ex fails. The `void*` is the X509 pointer
// from OpenSSL - taking it as void* keeps openssl/x509.h out of this
// header's transitive include set.
//
// NOTE: the resulting DN contains `=` between attribute and value
// (`CN=host,O=Acme`). This survives in-memory just fine but does NOT
// round-trip through an INI key (simpleini splits the line on the
// first `=`), so DN strings cannot be used as policy keys today.
// Prefer extract_peer_subject_cn / format_subject_cn_only when the
// result will be written to nsclient.ini as a settings key.
NSCP_NET_EXPORT std::string format_subject_dn_rfc2253(void* x509);

// Extract just the CN (common name) value from the peer certificate's
// Subject. Returns empty when there is no peer cert, no CN entry, or
// `ssl` is null. Used for the `client identity source = cn` mode, which
// is the safe choice for INI-stored permission policies because the
// resulting principal contains no `=` and round-trips through the
// settings store unchanged.
NSCP_NET_EXPORT std::string extract_peer_subject_cn(void* ssl);

// Format-only counterpart to extract_peer_subject_cn. Returns the CN
// value of `x509`'s Subject, or empty when no CN entry is present.
// Same void* / openssl-isolation convention as
// format_subject_dn_rfc2253. Exposed for unit testing.
NSCP_NET_EXPORT std::string format_subject_cn_only(void* x509);
#endif
NSCP_NET_EXPORT void validate_certificate(const std::string& certificate, std::list<std::string>& list);

// What adopt_file_owner() did.
enum class owner_handoff { not_needed, handed_over, failed };

// Hand a file this process generated to the account that has to read it.
//
// `nscp web install` and `nscp nrpe install` run under sudo on Linux while the
// packaged service runs as `nsclient`, and a generated private key is written
// readable by its owner only - so it is root's and the service cannot load it.
// `reference` is the directory whose owner the file is for: ${data-path}, which
// packaging creates and chowns to the service account (the same reference
// `nscp enroll` uses for the fleet identity). Nothing happens unless we are
// root and the reference belongs to someone else. Only the path itself changes
// owner, and only when it is a regular file we own with a single link, or a
// directory we own: it is opened O_NOFOLLOW and chowned by descriptor, because
// the directory holding a generated certificate can be one the service account
// writes to, and root chowning by path is how a planted symlink hands it
// /etc/shadow. A path that already has the reference's owner is not_needed.
//
// On Windows there is no owner to change: the account the service is
// configured to run as is given an entry of its own on the path instead
// (inherited by what is in it, for a directory), whatever `reference` is as
// long as there is one. Nothing is needed for LocalSystem, which can read
// what an administrator writes.
//
// This is the single-path counterpart of onboarding::adopt_owner, which hands
// over a tree by descending from the reference and therefore refuses a target
// outside it - by design, and exactly where a certificate lives on Linux
// (${certificate-path} is beside the configuration, not in ${data-path}). It also
// lives here rather than in libs/onboarding because the install commands of
// the check modules link nscp_net and not the fleet library.
NSCP_NET_EXPORT owner_handoff adopt_file_owner(const std::string& path, const std::string& reference, std::string& error);

// Whether `path` is a regular file owned by this process's user that nobody
// else can read (no group or other permission bits): what a generated private
// key looks like before adopt_file_owner() has handed it over. Lets a caller
// tell a key an earlier root run left behind from a certificate the operator
// installed readable, which is not this process's to give away. Never follows
// a symlink. Always false on Windows, where a generated key names the
// service's account from the start.
NSCP_NET_EXPORT bool is_private_to_caller(const std::string& path);

// Who adopt_file_owner() hands a file to, for a message: the owner of
// `reference`, or on Windows the account the service runs as.
NSCP_NET_EXPORT std::string service_account_name(const std::string& reference);

// The warning that ends a command which created something the service will not
// be able to use, or nothing. Asked after adopt_file_owner(), which fixes what
// it can: what is left is a caller who may not give a file away (neither root
// nor the service), a state directory that says root while the file's own
// folder belongs to somebody, and on Windows a service whose account is not
// known. Silent when who the service is cannot be told from the disk: a
// from-source install has nobody to hand anything to. `write`: reading it is
// not enough. Every command uses this one sentence (nscp/service_account.hpp).
NSCP_NET_EXPORT std::string service_access_warning(const std::vector<std::string>& paths, const std::string& reference, bool write = false);

// The command that repairs a failed handoff, for the message that reports it:
// `chown [-R] --reference=<reference> <target>`, or the icacls that gives the
// service's account access on Windows. Shared with `nscp enroll`.
NSCP_NET_EXPORT std::string service_repair_hint(const std::string& target, const std::string& reference, bool recursive);

// validate_certificate(), and when the certificate had to be generated, hand
// it to the owner of `owner_reference` as adopt_file_owner() does, along with
// any level of the certificate folder that had to be created (made traversable
// whatever the umask), reporting the outcome in `list`. A generated CA is
// handed over as its certificate only: the CA private key, which nothing in
// the server reads and which mints client certificates, stays with the caller
// (root), as does a folder created for it. Empty `owner_reference` skips the
// handoff.
NSCP_NET_EXPORT void validate_certificate(const std::string& certificate, std::list<std::string>& list, const std::string& owner_reference);

// The number of days before expiry at which the listeners start warning about
// their certificate (check_certificate_expiry).
constexpr long certificate_expiry_warning_days = 30;

// Append a warning to `list` when the certificate in `path` has expired or
// expires within `warning_days`. Nothing for a file that is not there or not
// readable (validate_certificate() reports those): this is only about dates.
// The warning names the command that renews a certificate NSClient++
// generated, and the clients that must then get the new file. Without OpenSSL
// it does nothing.
//
// Meant for the listeners, at start and on reload. Not for the clients: the
// NRPE client validates its connection on every query, and one warning per
// query is noise, not news.
NSCP_NET_EXPORT void check_certificate_expiry(const std::string& path, std::list<std::string>& list, long warning_days = certificate_expiry_warning_days);

// Substitute the host name placeholders in `spec`: ${hostname}, ${hostname_lc}
// and ${hostname_uc} are the system host name as reported; ${host}, ${domain},
// ${host_lc}, ${host_uc}, ${domain_lc} and ${domain_uc} are substituted from it
// after splitting on the first '.' into host and domain. Other text is
// preserved.
//
// The machine's addresses are available too (#349): ${address_ipv4} is the
// IPv4 address, and ${address_ipv6} the IPv6 address in its RFC 5952 canonical
// form (lowercase, compressed). The IPv6 variants ${address_ipv6_lc} /
// ${address_ipv6_uc} pick the case, and appending _comp / _uncomp
// (${address_ipv6_lc_uncomp}, ...) picks between the compressed
// (2001:db8::7) and the fully zero-padded eight-group form
// (2001:0db8:0000:0000:0000:0000:0000:0007). The address is the source
// address of the default route when there is one, otherwise the first
// non-loopback, non-link-local address the host name resolves to; a machine
// with no usable address in a family keeps that family's tokens unresolved.
//
// This is the half of expand_hostname which is safe to apply to a string that
// is not a host name spec - a settings context or an attachment path, say -
// since it only ever replaces a placeholder and never reinterprets the string
// as a whole (see the "auto" shorthands in expand_hostname).
NSCP_NET_EXPORT std::string expand_hostname_placeholders(std::string spec);

// The same substitution, but every substituted value is first passed through
// sanitize_path_component. Use this - not the plain variant - whenever the
// result names something on the local file system (an attachment target, a
// settings context): the host name is not fully under the operator's control
// (DHCP can set it on some systems), and a value carrying '/', '\' or a
// dots-only component must not be able to redirect a path the agent reads or
// writes with its (typically root/SYSTEM) privileges.
NSCP_NET_EXPORT std::string expand_hostname_placeholders_in_path(std::string spec);

// Format an IPv6 address for the ${address_ipv6*} placeholders: `compressed`
// picks between the RFC 5952 elided form (2001:db8::7) and the fully
// zero-padded eight-group form (2001:0db8:0000:0000:0000:0000:0000:0007),
// `uppercase` the case of the hex digits. Exposed for unit testing - the
// placeholder machinery resolves the address itself.
NSCP_NET_EXPORT std::string format_ipv6(const boost::asio::ip::address_v6& address, bool uppercase, bool compressed);

// Reduce `value` to characters safe inside a single path component: letters,
// digits, '.', '_' and '-' pass, anything else becomes '_', and a value that
// is nothing but dots ("." / "..") becomes "_". A legal RFC-952 host name
// comes through unchanged.
NSCP_NET_EXPORT std::string sanitize_path_component(std::string value);

// Resolve a hostname spec used by the various submit-clients.
//   "auto"     -> system host name as-is
//   "auto-lc"  -> system host name, lower-cased
//   "auto-uc"  -> system host name, upper-cased
//   anything else: expand_hostname_placeholders above.
NSCP_NET_EXPORT std::string expand_hostname(std::string spec);

class socket_exception : public std::exception {
  std::string error;
  // Diagnostic text that must never reach a caller. A request may supply the
  // file paths this layer opens (`ca=`, `certificate=`), and the reason a
  // load failed - "No such file or directory", "Permission denied", "no start
  // line" - answers "does this path exist and can the service read it?" for
  // any path, with the agent's privileges. So the reason goes in here and is
  // logged, while what() stays generic and is what a check response shows.
  std::string diagnostic;

 public:
  //////////////////////////////////////////////////////////////////////////
  /// Constructor takes an error message.
  /// @param error the error message
  explicit socket_exception(std::string error) noexcept : error(std::move(error)) {}
  //////////////////////////////////////////////////////////////////////////
  /// Constructor takes a caller-safe message and a log-only diagnostic.
  /// @param error the error message shown to the caller
  /// @param diagnostic the detail that only goes to the agent log
  socket_exception(std::string error, std::string diagnostic) noexcept : error(std::move(error)), diagnostic(std::move(diagnostic)) {}
  socket_exception(const socket_exception& other) noexcept : error(other.error), diagnostic(other.diagnostic) {}
  ~socket_exception() noexcept override = default;

  //////////////////////////////////////////////////////////////////////////
  /// Retrieve the error message from the exception.
  /// @return the error message
  const char* what() const noexcept override { return error.c_str(); }
  std::string reason() const { return error; }
  //////////////////////////////////////////////////////////////////////////
  /// Retrieve the log-only detail, empty when there is none.
  std::string detail() const { return diagnostic; }
  bool has_detail() const { return !diagnostic.empty(); }
};

struct connection_info {
  struct ssl_opts {
    ssl_opts() : enabled(false), debug_verify(false), tls_version("1.2+") {}

    ssl_opts(const ssl_opts& other)
        : enabled(other.enabled),
          debug_verify(other.debug_verify),
          certificate(other.certificate),
          certificate_format(other.certificate_format),
          certificate_key(other.certificate_key),
          ca_path(other.ca_path),
          allowed_ciphers(other.allowed_ciphers),
          dh_key(other.dh_key),
          verify_mode(other.verify_mode),
          tls_version(other.tls_version),
          ssl_options(other.ssl_options) {}
    ssl_opts& operator=(const ssl_opts& other) {
      enabled = other.enabled;
      debug_verify = other.debug_verify;
      certificate = other.certificate;
      certificate_format = other.certificate_format;
      certificate_key = other.certificate_key;
      ca_path = other.ca_path;
      allowed_ciphers = other.allowed_ciphers;
      dh_key = other.dh_key;
      verify_mode = other.verify_mode;
      tls_version = other.tls_version;
      ssl_options = other.ssl_options;
      return *this;
    }

    bool enabled;
    bool debug_verify;
    std::string certificate;
    std::string certificate_format;
    std::string certificate_key;
    std::string certificate_key_format;

    std::string ca_path;
    std::string allowed_ciphers;
    std::string dh_key;

    std::string verify_mode;
    std::string tls_version;
    std::string ssl_options;

    std::string to_string() const {
      std::stringstream ss;
      if (enabled) {
        if (debug_verify) {
          ss << "debug verify: on, ";
        }
        ss << "ssl enabled: " << verify_mode;
        if (!certificate.empty())
          ss << ", cert: " << certificate << " (" << certificate_format << "), " << certificate_key;
        else
          ss << ", no certificate";
        ss << ", dh: " << dh_key << ", ciphers: " << allowed_ciphers << ", ca: " << ca_path;
        ss << ", options: " << ssl_options;
        ss << ", tls version: " << tls_version;
      } else
        ss << "ssl disabled";
      return ss.str();
    }
#ifdef USE_SSL
    // `errors` collects the full diagnostic, including the file paths and the
    // OpenSSL reason. Several of those paths (`ca`, `certificate`, `dh`) are
    // request options on the client modules, so a caller that gets the reason
    // back can use a submission to ask "does this path exist and can the
    // service read it?" about any file. Pass `caller_safe_errors` wherever the
    // outcome is reported to whoever made the request: it receives a message
    // naming what failed and nothing else, while `errors` goes to the log.
    NSCP_NET_EXPORT void configure_ssl_context(boost::asio::ssl::context& context, std::list<std::string>& errors,
                                               std::list<std::string>* caller_safe_errors = nullptr) const;
    NSCP_NET_EXPORT boost::asio::ssl::context::verify_mode get_verify_mode() const;
    NSCP_NET_EXPORT long get_tls_min_version() const;
    NSCP_NET_EXPORT long get_tls_max_version() const;
    NSCP_NET_EXPORT boost::asio::ssl::context::file_format get_certificate_format() const;
    NSCP_NET_EXPORT boost::asio::ssl::context::file_format get_certificate_key_format() const;
    NSCP_NET_EXPORT long get_ctx_opts() const;
#endif
  };

  // constexpr, not a plain static const with an out-of-line definition: the
  // definition used to be compiled into every consumer along with the rest of
  // socket_helpers.cpp, but that file now lives only in nscp_net. A class
  // static is a data symbol, and reaching one across a DLL boundary needs
  // __declspec(dllimport) on the declaration - an exported .def entry alone is
  // not enough, so every consumer failed to link (LNK2001). C++17 makes a
  // constexpr static member implicitly inline, so each translation unit gets
  // the value directly and no symbol has to cross the boundary at all.
  static constexpr int backlog_default = 0;
  std::string address;
  int back_log;
  std::string port_;
  unsigned int thread_pool_size;
  unsigned int timeout;
  int retry;
  bool reuse;
  ssl_opts ssl;
  allowed_hosts_manager allowed_hosts;

  connection_info() : back_log(backlog_default), port_("0"), thread_pool_size(0), timeout(30), retry(2), reuse(true) {}

  connection_info(const connection_info& other)
      : address(other.address),
        back_log(other.back_log),
        port_(other.port_),
        thread_pool_size(other.thread_pool_size),
        timeout(other.timeout),
        retry(other.retry),
        reuse(other.reuse),
        ssl(other.ssl),
        allowed_hosts(other.allowed_hosts) {}
  connection_info& operator=(const connection_info& other) {
    address = other.address;
    back_log = other.back_log;
    port_ = other.port_;
    thread_pool_size = other.thread_pool_size;
    timeout = other.timeout;
    retry = other.retry;
    reuse = other.reuse;
    ssl = other.ssl;
    allowed_hosts = other.allowed_hosts;
    return *this;
  }

  NSCP_NET_EXPORT std::list<std::string> validate_ssl() const;
  NSCP_NET_EXPORT std::list<std::string> validate() const;
  // check_certificate_expiry() for the certificate this listener serves and,
  // when it verifies its peers, the CA it verifies them against. Empty when
  // SSL is off. Separate from validate() because the clients call that on
  // every connection, and an expiry warning belongs in the start-up log.
  NSCP_NET_EXPORT std::list<std::string> validate_expiry() const;
#ifdef USE_SSL
  // True when the parsed `verify mode` actually asks for the peer's
  // certificate to be validated. Without verify_peer the handshake accepts
  // whatever certificate the other end presents, so `ssl = true` on its own
  // buys encryption with no authentication at all.
  NSCP_NET_EXPORT bool verifies_peer() const;
#endif

  bool get_reuse() const { return reuse; }
  std::string get_port() const { return port_; }
  unsigned short get_int_port() const { return str::stox<unsigned short>(port_); }
  std::string get_address() const { return address; }
  std::string get_endpoint_string() const { return address + ":" + get_port(); }
  NSCP_NET_EXPORT long get_ctx_opts() const;

  std::string to_string() const {
    std::stringstream ss;
    ss << "address: " << get_endpoint_string();
    ss << ", " << ssl.to_string();
    return ss.str();
  }
};

// True when a CLIENT `verify mode` string leaves TLS peer verification off -
// the mode parses, but no token in it enables certificate-chain verification,
// so the connection accepts whatever certificate the peer presents. Client
// modules use this to warn before sending credentials to an unverified peer.
//
// Only for the `verify mode` that verify_mode_parser() consumes (the outbound
// http/client path), which this mirrors token for token: `peer`, `certificate`
// and `peer-cert` turn verification on, an empty string resolves to
// verify_none, and a string the parser would REJECT is not "disabled" - it
// throws, so no connection is made at all and the attempt reports the
// configuration error itself. NOT for connection_info::ssl_opts::verify_mode:
// that one has its own parser (ssl_opts::get_verify_mode) with a wider
// vocabulary - `client-once`, `workarounds` and `single` are accepted there and
// rejected here, so this would answer for a mode it never saw. The mirroring is
// pinned by a test against verify_mode_parser (socket_helpers_test.cpp).
//
// Lives outside USE_SSL because it is pure string logic and its callers are
// built with or without OpenSSL.
NSCP_NET_EXPORT bool client_verify_mode_disables_verification(const std::string& verify_mode);

#ifdef USE_SSL
// Parse a `tls version` setting into the context method to construct.
// An exact version ("1.2", "tlsv1.3") maps to the version-pinned method, which
// negotiates that version ONLY. A trailing '+' ("1.2+") and the value "any"
// map to the generic TLS method, which negotiates the highest version both
// sides support; the floor a '+' form asks for is NOT part of the method -
// apply it with apply_tls_min_version() on the constructed context, or the
// '+' silently means "any".
NSCP_NET_EXPORT boost::asio::ssl::context_base::method tls_method_parser(const std::string& tls_version);
// The minimum protocol version a `tls version` setting asks for: the matching
// SSL TLS1_x_VERSION constant for a '+' form ("1.2+"), 0 when the setting
// carries no floor (exact versions pin via the method; "any" has no floor).
NSCP_NET_EXPORT long tls_min_version_parser(const std::string& tls_version);
// Apply the floor a '+' form asks for to a constructed context; no-op for
// settings without one. Every context built from tls_method_parser() needs
// this, or "1.2+" degrades to "any".
NSCP_NET_EXPORT void apply_tls_min_version(boost::asio::ssl::context& ctx, const std::string& tls_version);
NSCP_NET_EXPORT boost::asio::ssl::verify_mode verify_mode_parser(const std::string& verify_mode);

// Point a context at a trust anchor: a PEM bundle *file* or a hashed
// certificate *directory* (OpenSSL's -CApath layout). Which one is decided by
// what is on disk, so operators can hand either to a `ca` option - a directory
// is what every distribution actually ships (/etc/ssl/certs), and
// load_verify_file() on one fails with an opaque OpenSSL error. An empty path
// or the literal "none" is a no-op. Throws socket_exception on failure.
NSCP_NET_EXPORT void load_verify_location(boost::asio::ssl::context& ctx, const std::string& ca);

// Whole days until the peer's certificate expires, negative once it already
// has. Returns none when the peer presented no certificate at all, so a caller
// can tell that apart from "expired a day ago" - collapsing both to -1 loses a
// distinction that matters when the number drives an alert.
NSCP_NET_EXPORT boost::optional<long> peer_certificate_expiry_days(SSL* ssl);

// A pinned server certificate, parsed once so the pin can be enforced as a pin.
//
// Adding the pinned PEM to the trust store and turning hostname verification
// off - which is what pinning used to mean here - is only a pin when the PEM is
// the server's own leaf certificate. Hand out an intermediate or a public CA
// instead and the same code accepts *any* certificate that chains to it, for
// any name, which is weaker than ordinary verification rather than stronger.
// So the leaf's SubjectPublicKeyInfo digest is recorded and compared at
// handshake time, and a PEM that is itself a CA keeps the hostname check.
struct pinned_certificate {
  // Lower-case hex SHA-256 of the certificate's SubjectPublicKeyInfo. The SPKI
  // rather than the whole certificate, so a server that renews with the same
  // key keeps matching its pin.
  std::string spki_sha256;
  // basicConstraints says CA:TRUE. Then the PEM names an issuer, not a server,
  // and the only identity check available is the name in the certificate it
  // signed - so hostname verification has to stay on.
  bool is_ca = false;
  // False when the PEM could not be parsed at all; `error` says why.
  bool valid = false;
  std::string error;
};

NSCP_NET_EXPORT pinned_certificate parse_pinned_certificate(const std::string& pem);

// SPKI SHA-256 of an X509, in the same form parse_pinned_certificate produces.
// Empty when the digest cannot be computed.
NSCP_NET_EXPORT std::string certificate_spki_sha256(X509* cert);

// Read one certificate's details. The borrowed certificate is only read; the
// caller keeps ownership.
//
// Separate from peer_certificate_details() because of WHEN each is available.
// SSL_get_peer_certificate() returns a certificate only once the chain has
// VERIFIED: under a verifying mode, a certificate that is expired, self-signed
// or issued by an unknown CA aborts the handshake before OpenSSL stores it, so
// reading it afterwards says nothing about the certificate that was rejected -
// which is the one worth reporting. A verify callback runs before that
// decision and is handed the certificate, so it can capture the details here.
NSCP_NET_EXPORT boost::optional<peer_certificate> certificate_details(const X509* certificate);

// Read the peer's certificate details. none when there is no peer certificate
// (a plain connection, a peer that presented none, or a handshake that failed
// verification before OpenSSL stored one - see certificate_details), which the
// caller must keep distinct from an expired one - see
// peer_certificate_expiry_days.
NSCP_NET_EXPORT boost::optional<peer_certificate> peer_certificate_details(SSL* ssl);

// certificate_details() of the first certificate in a PEM file - the file a
// listener serves, which may also hold the private key (write_certs() puts
// both in one file). none, with the reason in `error`, when the file cannot be
// read or holds no PEM certificate.
NSCP_NET_EXPORT boost::optional<peer_certificate> certificate_file_details(const std::string& path, std::string& error);

// Whether `details` describe a certificate write_certs() generated: self-signed,
// `CN=generated-certificate` and `O=NSClient++`. Renewal replaces only those -
// a certificate an operator installed, CA-issued or self-made, is theirs to
// replace, and overwriting it with a self-signed one would break every client
// that trusts its issuer.
NSCP_NET_EXPORT bool is_generated_certificate(const peer_certificate& details);

// OpenSSL's verdict on the chain, as the human-readable string behind
// SSL_get_verify_result: "ok" when the chain verified, otherwise the reason
// ("unable to get local issuer certificate", "certificate has expired", ...).
//
// The verdict is recorded whether or not `verify` was on: with verification
// off OpenSSL still walks the chain and stores the result, it just does not
// fail the handshake over it. That is what lets a check report *why* a chain
// is untrusted without refusing to connect - and why this string alone must
// never be read as "the peer is authenticated". Only the handshake succeeding
// under a verifying mode means that.
NSCP_NET_EXPORT std::string peer_verify_result(SSL* ssl);

// True when that verdict is X509_V_OK.
//
// Only meaningful after a handshake that SUCCEEDED. After one that failed it
// is ambiguous: OpenSSL reports X509_V_OK both when the chain was fine and
// something else broke, and when verification never ran at all - a reset, a
// timeout, a rejected TLS version. A caller handling a failed handshake can
// use it to tell "no chain reason to report" from a real one, but must never
// read it as "the peer verified".
NSCP_NET_EXPORT bool peer_verify_ok(SSL* ssl);
#endif

namespace io {
NSCP_NET_EXPORT void set_result(boost::optional<boost::system::error_code>* a, const boost::system::error_code& b);

struct timed_writer : std::enable_shared_from_this<timed_writer> {
  boost::asio::io_context& io_service;
  boost::asio::steady_timer timer;

  boost::optional<boost::system::error_code> timer_result;
  boost::optional<boost::system::error_code> read_result;

  explicit timed_writer(boost::asio::io_context& io_service) : io_service(io_service), timer(io_service) {}
  ~timed_writer() {
    // cancel() can throw, and an exception escaping a destructor risks
    // std::terminate during stack unwinding. The non-throwing cancel(ec)
    // overload is deprecated/removed under BOOST_ASIO_NO_DEPRECATED, so we use
    // the throwing overload and swallow any error here.
    try {
      timer.cancel();
    } catch (...) {
    }
  }
  void start_timer(const std::chrono::milliseconds duration) {
    timer.expires_after(duration);
    auto self(shared_from_this());
    timer.async_wait([self](const auto& e) { self->set_result(&self->timer_result, e); });
  }
  void stop_timer() { timer.cancel(); }

  template <typename AsyncWriteStream, typename MutableBufferSequence>
  void write(AsyncWriteStream& stream, MutableBufferSequence& buffer) {
    auto self(shared_from_this());
    async_write(stream, buffer, [self](const auto& e) { self->set_result(&self->read_result, e); });
  }

  template <typename AsyncWriteStream, typename Socket, typename MutableBufferSequence>
  bool write_and_wait(AsyncWriteStream& stream, Socket& socket, const MutableBufferSequence& buffer) {
    write(stream, buffer);
    return wait(socket);
  }

  template <typename Socket>
  bool wait(Socket& socket) {
    io_service.restart();
    while (io_service.run_one()) {
      if (read_result) {
        read_result.reset();
        return true;
      } else if (timer_result) {
        socket.close();
        return false;
      }
    }
    return false;
  }

  void set_result(boost::optional<boost::system::error_code>* a, boost::system::error_code ec) {
    if (!ec) a->reset(ec);
  }
};

template <typename AsyncWriteStream, typename RawSocket, typename MutableBufferSequence>
bool write_with_timeout(boost::asio::io_context& io_service, AsyncWriteStream& sock, RawSocket& rawSocket, const MutableBufferSequence& buffers,
                        const std::chrono::milliseconds duration) {
  boost::optional<boost::system::error_code> timer_result;
  boost::asio::steady_timer timer(io_service);
  timer.expires_after(duration);
  timer.async_wait([&timer_result](const auto& e) { set_result(&timer_result, e); });

  boost::optional<boost::system::error_code> write_result;
  // Record both success and failure here (unlike the timer, whose handler
  // ignores its own cancellation). If write errors were dropped, the call would
  // block until the timeout elapsed and then report a (false) timeout instead.
  async_write(sock, buffers, [&write_result](const auto& e) { write_result = e; });

  io_service.restart();
  while (io_service.run_one()) {
    if (write_result) {
      // cancel() can throw (the non-throwing cancel(ec) overload is removed
      // under BOOST_ASIO_NO_DEPRECATED). Swallow that incidental failure so a
      // completed write is reported reliably; a genuine write error is still
      // surfaced explicitly below.
      try {
        timer.cancel();
      } catch (...) {
      }
      if (write_result.value()) throw boost::system::system_error(write_result.value());
      return true;
    } else if (timer_result) {
      rawSocket.close();
      return false;
    }
  }

  return false;
}

struct timed_reader : std::enable_shared_from_this<timed_reader> {
  boost::asio::io_context& io_service;
  std::chrono::milliseconds duration;
  boost::asio::steady_timer timer;

  boost::optional<boost::system::error_code> timer_result;
  boost::optional<boost::system::error_code> write_result;

  explicit timed_reader(boost::asio::io_context& io_service) : io_service(io_service), duration(0), timer(io_service) {}
  ~timed_reader() {
    // cancel() can throw, and an exception escaping a destructor risks
    // std::terminate during stack unwinding. The non-throwing cancel(ec)
    // overload is deprecated/removed under BOOST_ASIO_NO_DEPRECATED, so we use
    // the throwing overload and swallow any error here.
    try {
      timer.cancel();
    } catch (...) {
    }
  }

  void start_timer(const std::chrono::milliseconds duration_) {
    timer.expires_after(duration_);
    auto self(shared_from_this());
    timer.async_wait([self](const auto& e) { self->set_result(&self->timer_result, e); });
  }
  void stop_timer() { timer.cancel(); }

  template <typename AsyncWriteStream, typename MutableBufferSequence>
  void read(AsyncWriteStream& stream, const MutableBufferSequence& buffers) {
    auto self(shared_from_this());
    async_read(stream, buffers, [self](const auto& e) { self->set_result(&self->write_result, e); });
  }

  template <typename AsyncWriteStream, typename Socket, typename MutableBufferSequence>
  bool read_and_wait(AsyncWriteStream& stream, Socket& socket, const MutableBufferSequence& buffers) {
    read(stream, buffers);
    return wait(socket);
  }
  template <typename Socket>
  bool wait(Socket& socket) {
    io_service.restart();
    while (io_service.run_one()) {
      if (write_result) {
        write_result.reset();
        return true;
      } else if (timer_result) {
        socket.close();
        return false;
      }
    }
    return false;
  }
  void set_result(boost::optional<boost::system::error_code>* a, boost::system::error_code ec) {
    if (!ec) a->reset(ec);
  }
};

template <typename AsyncReadStream, typename RawSocket, typename MutableBufferSequence>
bool read_with_timeout(boost::asio::io_context& io_service, AsyncReadStream& sock, RawSocket& rawSocket, const MutableBufferSequence& buffers,
                       const std::chrono::milliseconds duration) {
  boost::optional<boost::system::error_code> timer_result;
  boost::asio::steady_timer timer(io_service);
  timer.expires_after(duration);
  timer.async_wait([&timer_result](const auto& e) { set_result(&timer_result, e); });

  boost::optional<boost::system::error_code> read_result;
  // Record both success and failure here (unlike the timer, whose handler
  // ignores its own cancellation). If read errors were dropped, the call would
  // block until the timeout elapsed and then report a (false) timeout instead.
  async_read(sock, buffers, [&read_result](const auto& e) { read_result = e; });

  io_service.restart();
  while (io_service.run_one()) {
    if (read_result) {
      // cancel() can throw (the non-throwing cancel(ec) overload is removed
      // under BOOST_ASIO_NO_DEPRECATED). Swallow that incidental failure so a
      // completed read is reported reliably; a genuine read error is still
      // surfaced explicitly below.
      try {
        timer.cancel();
      } catch (...) {
      }
      if (read_result.value()) throw boost::system::system_error(read_result.value());
      return true;
    } else if (timer_result) {
      rawSocket.close();
      return false;
    }
  }

  return false;
}
}  // namespace io
}  // namespace socket_helpers
