// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// A made-up Icinga CA and the certificates it signs, and a scratch folder to
// put them in, for the tests of the agent's identity.

#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <net/socket/socket_helpers.hpp>
#include <stdexcept>
#include <string>

#include "icinga_agent_openssl.hpp"

namespace icinga_agent {
namespace test_support {

struct signed_identity {
  std::string key_pem;
  std::string cert_pem;
};

inline ossl::bio_ptr read_only_bio(const std::string &pem) { return ossl::bio_ptr(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()))); }

inline ossl::x509_ptr parse_certificate(const std::string &pem) {
  ossl::x509_ptr cert(PEM_read_bio_X509(read_only_bio(pem).get(), nullptr, nullptr, nullptr));
  if (!cert) throw std::runtime_error("test setup: unreadable certificate");
  return cert;
}

inline ossl::evp_pkey_ptr parse_key(const std::string &pem) {
  ossl::evp_pkey_ptr key(PEM_read_bio_PrivateKey(read_only_bio(pem).get(), nullptr, nullptr, nullptr));
  if (!key) throw std::runtime_error("test setup: unreadable key");
  return key;
}

inline std::string to_pem(X509 *cert) {
  const ossl::bio_ptr bio(BIO_new(BIO_s_mem()));
  if (!bio || PEM_write_bio_X509(bio.get(), cert) != 1) throw std::runtime_error("test setup: cannot write a certificate");
  char *data = nullptr;
  const long size = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<std::size_t>(size));
}

class test_ca {
 public:
  explicit test_ca(const std::string &name) : ca_(socket_helpers::generate_self_signed(name, 2048, 30, true)) {}

  const std::string &cert_pem() const { return ca_.cert_pem; }

  // A new key and a certificate for it, signed by this CA.
  signed_identity issue(const std::string &cn) const {
    const socket_helpers::generated_certificate generated = socket_helpers::generate_self_signed(cn, 2048, 30, false);
    return sign({generated.key_pem, generated.cert_pem}, cn, 1);
  }

  // Another certificate for the key `existing` has.
  signed_identity reissue(const signed_identity &existing, const std::string &cn) const { return sign(existing, cn, 2); }

 private:
  signed_identity sign(const signed_identity &from, const std::string &cn, const long serial) const {
    const ossl::x509_ptr issuer = parse_certificate(ca_.cert_pem);
    const ossl::evp_pkey_ptr issuer_key = parse_key(ca_.key_pem);
    const ossl::evp_pkey_ptr key = parse_key(from.key_pem);
    const ossl::x509_ptr cert(X509_new());
    const std::unique_ptr<X509_NAME, decltype(&::X509_NAME_free)> subject(X509_NAME_new(), ::X509_NAME_free);
    const bool ok = cert && subject && X509_set_version(cert.get(), 2) == 1 && ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), serial) == 1 &&
                    X509_gmtime_adj(X509_getm_notBefore(cert.get()), 0) != nullptr && X509_gmtime_adj(X509_getm_notAfter(cert.get()), 86400) != nullptr &&
                    X509_set_pubkey(cert.get(), key.get()) == 1 &&
                    X509_NAME_add_entry_by_txt(subject.get(), "CN", MBSTRING_UTF8, reinterpret_cast<const unsigned char *>(cn.c_str()), -1, -1, 0) == 1 &&
                    X509_set_subject_name(cert.get(), subject.get()) == 1 &&
                    X509_set_issuer_name(cert.get(), X509_get_subject_name(issuer.get())) == 1 && X509_sign(cert.get(), issuer_key.get(), EVP_sha256()) != 0;
    if (!ok) throw std::runtime_error("test setup: cannot sign a certificate");
    return {from.key_pem, to_pem(cert.get())};
  }

  socket_helpers::generated_certificate ca_;
};

// A folder of its own under the temporary directory, removed with the object.
class scratch_folder {
 public:
  scratch_folder() : path_(boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-icinga-%%%%-%%%%")) {
    boost::filesystem::create_directories(path_);
  }
  ~scratch_folder() {
    boost::system::error_code ignored;
    boost::filesystem::remove_all(path_, ignored);
  }
  scratch_folder(const scratch_folder &) = delete;
  scratch_folder &operator=(const scratch_folder &) = delete;
  const boost::filesystem::path &path() const { return path_; }

 private:
  boost::filesystem::path path_;
};

inline void write_file(const boost::filesystem::path &path, const std::string &content) {
  std::ofstream out(path.string().c_str(), std::ios::binary);
  out << content;
  if (!out.flush()) throw std::runtime_error("test setup: cannot write " + path.string());
}

inline std::string read_file(const boost::filesystem::path &path) {
  std::ifstream in(path.string().c_str(), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// What `call` threw, or an empty string when it returned.
inline std::string error_of(const std::function<void()> &call) {
  try {
    call();
  } catch (const std::runtime_error &e) {
    return e.what();
  }
  return std::string();
}

}  // namespace test_support
}  // namespace icinga_agent
