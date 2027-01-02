// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "cert_filter.hpp"

namespace cert_source {

// A raw DER-encoded certificate tagged with where it came from. This is the
// common currency between the platform sources: the Windows store source
// (crypt32) collects DER blobs and hands them here, keeping all OpenSSL logic in
// cert_source_openssl.cpp.
struct der_cert {
  std::vector<unsigned char> der;
  std::string source;
  std::string store;
};

// Parse a batch of DER certificates, fill every field (including the security
// fields and trust), and append the resulting filter objects to `out`. Trust is
// evaluated against `ca_file` (a CA bundle) or the system default store when it
// is empty, using the whole batch as candidate intermediates. Cross-platform
// (OpenSSL). Per-cert parse failures are appended to `errors`.
void finalize_der_batch(const std::vector<der_cert> &ders, const std::string &ca_file, std::vector<cert_filter::filter_obj_ptr> &out,
                        std::vector<std::string> &errors);

// Load every certificate found in the given files (PEM may hold several, PKCS#12
// .pfx is supported with `password`) or, when a path is a directory, in the
// files it contains (recursively when `recurse`). Cross-platform (OpenSSL).
// Appends to `out`; per-file problems are appended to `errors` but do not abort
// the scan.
void load_files(const std::vector<std::string> &paths, bool recurse, const std::string &ca_file, const std::string &password,
                std::vector<cert_filter::filter_obj_ptr> &out, std::vector<std::string> &errors);

// The bundle to load on top of OpenSSL's default trust paths, or an empty
// string when those are enough.
//
// OpenSSL's defaults are a file and a directory compiled into the library. A
// library built somewhere else than the machine it runs on can point at paths
// that machine does not have - the macOS package bundles Homebrew's OpenSSL,
// whose paths are under Homebrew's prefix, onto hosts without Homebrew. Then
// the default store is empty and every certificate reads as untrusted. When
// neither default exists, and only then, the answer is `configured`: the
// system bundle the agent was built to use (${ca-path}), provided it exists.
// `openssl_file` and `openssl_dir` are the effective defaults, i.e. with
// SSL_CERT_FILE / SSL_CERT_DIR already applied, so an operator's override is
// never second-guessed when it names something real.
std::string fallback_trust_bundle(const std::string &openssl_file, const std::string &openssl_dir, const std::string &configured,
                                  const std::function<bool(const std::string &)> &exists);

#ifdef WIN32
// Enumerate the certificates in a Windows system store (e.g. "My", "Root") at
// the given location ("LocalMachine" or "CurrentUser"). Windows only.
void load_store(const std::string &store, const std::string &location, const std::string &ca_file, std::vector<cert_filter::filter_obj_ptr> &out,
                std::string &error);
#endif

}  // namespace cert_source
