// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <algorithm>
#include <boost/algorithm/string/replace.hpp>
#include <boost/json.hpp>
#include <bytes/base64.hpp>
#include <cctype>
#include <limits>
#include <map>
#include <memory>
#include <onboarding/bundle_crypto.hpp>
#include <onboarding/facts_pacer.hpp>
#include <onboarding/sync.hpp>
#include <string>
#include <vector>

namespace json = boost::json;

namespace {

struct evp_pkey_deleter {
  void operator()(EVP_PKEY *p) const { EVP_PKEY_free(p); }
};
struct evp_md_ctx_deleter {
  void operator()(EVP_MD_CTX *p) const { EVP_MD_CTX_free(p); }
};
struct x509_deleter {
  void operator()(X509 *p) const { X509_free(p); }
};
struct bio_deleter {
  void operator()(BIO *p) const { BIO_free(p); }
};
typedef std::unique_ptr<EVP_PKEY, evp_pkey_deleter> pkey_ptr;

pkey_ptr generate_ed25519() {
  EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
  EVP_PKEY *key = nullptr;
  EVP_PKEY_keygen_init(ctx);
  EVP_PKEY_keygen(ctx, &key);
  EVP_PKEY_CTX_free(ctx);
  return pkey_ptr(key);
}

// A key of the wrong algorithm, for the "not an Ed25519 key" cases. Built the
// portable way so it also works against OpenSSL 1.1.1.
pkey_ptr generate_rsa() {
  EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
  EVP_PKEY *key = nullptr;
  EVP_PKEY_keygen_init(ctx);
  EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, 2048);
  EVP_PKEY_keygen(ctx, &key);
  EVP_PKEY_CTX_free(ctx);
  return pkey_ptr(key);
}

std::string public_key_pem(EVP_PKEY *key) {
  const std::unique_ptr<BIO, bio_deleter> bio(BIO_new(BIO_s_mem()));
  PEM_write_bio_PUBKEY(bio.get(), key);
  char *data = nullptr;
  const long len = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<std::size_t>(len));
}

// An Ed25519 signature over `message`, base64 encoded - the raw primitive, for
// tests that need to sign something other than a well-formed descriptor.
std::string sign_raw(EVP_PKEY *key, const std::string &message) {
  const std::unique_ptr<EVP_MD_CTX, evp_md_ctx_deleter> ctx(EVP_MD_CTX_new());
  EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key);
  std::size_t sig_len = 0;
  EVP_DigestSign(ctx.get(), nullptr, &sig_len, reinterpret_cast<const unsigned char *>(message.data()), message.size());
  std::string signature(sig_len, '\0');
  EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char *>(&signature[0]), &sig_len, reinterpret_cast<const unsigned char *>(message.data()),
                 message.size());
  signature.resize(sig_len);
  return bytes::base64_encode(signature);
}

// The descriptor a desired-state response would carry for `payload`: plausible
// values for everything the signature covers.
onboarding::bundle_descriptor descriptor_for(const std::string &payload) {
  onboarding::bundle_descriptor descriptor;
  descriptor.tenant_id = 7;
  descriptor.bundle_id = "01M2HWFQ4RGMZSZ6Z7CTCQCBHV";
  descriptor.name = "checks";
  descriptor.version = "1.0.0";
  descriptor.format = "plain";
  descriptor.sha256_hex = onboarding::sha256_hex(payload);
  return descriptor;
}

// Sign the fleet way: an Ed25519 signature over the bundle descriptor, base64
// encoded. Ed25519 hashes internally, so the descriptor is signed directly.
std::string sign_bundle(EVP_PKEY *key, const onboarding::bundle_descriptor &descriptor) {
  return sign_raw(key, descriptor.signing_bytes());
}

// A minimal self-signed certificate expiring `seconds` from now (negative for
// one that has already expired).
std::string make_cert_expiring_in_seconds(const long seconds) {
  const pkey_ptr key = generate_ed25519();
  const std::unique_ptr<X509, x509_deleter> cert(X509_new());
  X509_set_version(cert.get(), 2);
  ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), 1);
  X509_gmtime_adj(X509_getm_notBefore(cert.get()), seconds < 0 ? seconds - 3600 : -3600);
  X509_gmtime_adj(X509_getm_notAfter(cert.get()), seconds);
  X509_set_pubkey(cert.get(), key.get());
  X509_NAME *name = X509_NAME_new();
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("test"), -1, -1, 0);
  X509_set_subject_name(cert.get(), name);
  X509_set_issuer_name(cert.get(), name);
  X509_NAME_free(name);
  X509_sign(cert.get(), key.get(), nullptr);
  const std::unique_ptr<BIO, bio_deleter> bio(BIO_new(BIO_s_mem()));
  PEM_write_bio_X509(bio.get(), cert.get());
  char *data = nullptr;
  const long len = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<std::size_t>(len));
}

// A minimal self-signed certificate expiring `days` from now.
std::string make_cert_expiring_in(const long days) { return make_cert_expiring_in_seconds(days * 24 * 3600); }

// A 64 character hex digest made of one repeated character - shape-valid
// without pretending to be a real digest.
std::string hex64(const char c) { return std::string(64, c); }

// The shape of a well-formed bundle entry; tests override one member at a time
// to send exactly one hostile field.
json::object valid_bundle() {
  json::object bundle;
  bundle["id"] = "b-1";
  bundle["name"] = "demo";
  bundle["version"] = "1.0";
  bundle["sha256"] = hex64('a');
  bundle["signature"] = "c2lnbmF0dXJl";
  bundle["url"] = "/agent/v1/bundles/b-1";
  bundle["priority"] = 100;
  return bundle;
}

json::object valid_state() {
  json::object root;
  // Required whenever the response carries bundles: it is the first field of
  // every bundle's signing descriptor.
  root["tenant_id"] = 7;
  root["state_hash"] = "h1";
  root["next_poll_in_seconds"] = 30;
  root["merged_config_json"] = json::object();
  root["bundles"] = json::array();
  return root;
}

/** A JSON string value; boost::json::value has no implicit std::string ctor
 * (and the strings here contain embedded nuls, so length matters). */
json::value jstr(const std::string &value) { return json::value(json::string_view(value.data(), value.size())); }

/** A desired-state body whose single bundle has `key` replaced by `value`. */
std::string bundle_with(const char *key, const json::value &value) {
  json::object bundle = valid_bundle();
  bundle[key] = value;
  json::object root = valid_state();
  root["bundles"] = json::array{bundle};
  return json::serialize(root);
}
std::string bundle_with(const char *key, const std::string &value) { return bundle_with(key, jstr(value)); }
std::string bundle_with(const char *key, const char *value) { return bundle_with(key, jstr(value)); }

/** A desired-state body with a top level `key` replaced by `value`. */
std::string state_with(const char *key, const json::value &value) {
  json::object root = valid_state();
  root[key] = value;
  return json::serialize(root);
}
std::string state_with(const char *key, const std::string &value) { return state_with(key, jstr(value)); }
std::string state_with(const char *key, const char *value) { return state_with(key, jstr(value)); }

/** The body must be rejected as fatal, and the error must not echo the hostile
 * value back (the message is logged and reported to the server). */
void expect_rejected(const std::string &body, const std::string &must_not_leak = std::string()) {
  try {
    onboarding::parse_desired_state(body);
    FAIL() << "expected onboarding_error for " << body;
  } catch (const onboarding::onboarding_error &e) {
    EXPECT_FALSE(e.retryable()) << e.what();
    if (!must_not_leak.empty()) {
      EXPECT_EQ(std::string(e.what()).find(must_not_leak), std::string::npos) << "hostile value leaked into: " << e.what();
    }
  }
}

}  // namespace

// --- desired state ----------------------------------------------------------

TEST(SyncDesiredState, ParsesAndSortsBundlesByPriority) {
  const std::string body =
      "{\"tenant_id\": 7, \"state_hash\": \"h1\", \"next_poll_in_seconds\": 30, \"merged_config_json\": {},"
      "\"bundles\": ["
      "{\"id\": \"b2\", \"name\": \"second\", \"version\": \"2.0\", \"sha256\": \"" +
      hex64('b') +
      "\", \"signature\": \"sig2\", \"url\": \"/agent/v1/bundles/b2\", \"priority\": 200},"
      "{\"id\": \"b1\", \"name\": \"first\", \"version\": \"1.0\", \"sha256\": \"" +
      hex64('d') +
      "\", \"signature\": \"sig1\", \"url\": \"/agent/v1/bundles/b1\", \"priority\": 100}"
      "]}";
  const onboarding::desired_state state = onboarding::parse_desired_state(body);
  EXPECT_EQ(state.tenant_id, 7);
  EXPECT_EQ(state.state_hash, "h1");
  EXPECT_EQ(state.next_poll_in_seconds, 30u);
  EXPECT_EQ(state.merged_config_json, "{}");
  ASSERT_EQ(state.bundles.size(), 2u);
  EXPECT_EQ(state.bundles[0].id, "b1");
  EXPECT_EQ(state.bundles[0].priority, 100);
  EXPECT_EQ(state.bundles[1].id, "b2");
  EXPECT_EQ(state.bundles[1].url, "/agent/v1/bundles/b2");
}

TEST(SyncDesiredState, MissingStateHashThrows) {
  EXPECT_THROW(onboarding::parse_desired_state("{\"next_poll_in_seconds\": 30}"), onboarding::onboarding_error);
}

TEST(SyncDesiredState, EmptyBundlesIsFine) {
  const onboarding::desired_state state = onboarding::parse_desired_state("{\"state_hash\": \"h\", \"bundles\": []}");
  EXPECT_TRUE(state.bundles.empty());
  EXPECT_EQ(state.next_poll_in_seconds, 60u) << "default poll interval when the field is absent";
}

TEST(SyncDesiredState, ParseNextPoll) {
  EXPECT_EQ(onboarding::parse_next_poll("{\"next_poll_in_seconds\": 42}").value_or(0), 42u);
  EXPECT_FALSE(onboarding::parse_next_poll("{}"));
  EXPECT_FALSE(onboarding::parse_next_poll("not json"));
}

// --- desired state: hostile / malformed payloads -----------------------------
//
// The desired state is only as trustworthy as the channel it arrives on, and
// its fields are used in URLs, as file names and as OpenSSL inputs. Everything
// below is a value a compromised (or simply buggy) server could send.

TEST(SyncDesiredStateHostile, StateHashCannotSmuggleARequestLine) {
  // The hash goes back in "?current_hash=<hash>": a CR/LF would let the server
  // append whatever it likes to our request.
  expect_rejected(state_with("state_hash", "h1\r\nX-Injected: 1"), "X-Injected");
  expect_rejected(state_with("state_hash", "h1\nh2"));
  expect_rejected(state_with("state_hash", "h1 h2"));
  expect_rejected(state_with("state_hash", "h1&admin=1"), "admin");
  expect_rejected(state_with("state_hash", "h1#frag"));
  expect_rejected(state_with("state_hash", "h1%0aX"));
}

TEST(SyncDesiredStateHostile, StateHashIsLengthBounded) {
  EXPECT_NO_THROW(onboarding::parse_desired_state(state_with("state_hash", std::string(128, 'a'))));
  expect_rejected(state_with("state_hash", std::string(129, 'a')));
}

TEST(SyncDesiredStateHostile, StateHashAcceptsTheFormsAServerActuallyUses) {
  // hex, "sha256:<hex>", base64 and base64url all have to keep working.
  for (const std::string hash : {hex64('f'), "sha256:" + hex64('0'), std::string("Zm9vYmFy+/8="), std::string("Zm9vYmFy-_8")}) {
    const onboarding::desired_state state = onboarding::parse_desired_state(state_with("state_hash", hash));
    EXPECT_EQ(state.state_hash, hash);
  }
}

TEST(SyncDesiredStateHostile, StateHashMustBePresentAndAString) {
  expect_rejected("{\"state_hash\": \"\"}");
  expect_rejected("{\"state_hash\": 42}");
  expect_rejected("{\"state_hash\": null}");
  expect_rejected("{\"state_hash\": [\"h\"]}");
}

TEST(SyncDesiredState, TenantIdIsRequiredOnlyWhenThereAreBundlesToVerify) {
  // It exists solely to build the signing descriptor, so a response with no
  // bundles does not need it - but one with bundles deserves a clear error
  // rather than the "signature verification failed" it would become.
  const onboarding::desired_state empty = onboarding::parse_desired_state("{\"state_hash\": \"h\", \"bundles\": []}");
  EXPECT_EQ(empty.tenant_id, 0);

  json::object root = valid_state();
  root.erase("tenant_id");
  root["bundles"] = json::array{valid_bundle()};
  expect_rejected(json::serialize(root));
}

TEST(SyncDesiredStateHostile, TenantIdMustBeAnInteger) {
  for (const json::value &bad : {json::value("7"), json::value(7.5), json::value(), json::value(json::array{7})}) {
    json::object root = valid_state();
    root["tenant_id"] = bad;
    root["bundles"] = json::array{valid_bundle()};
    expect_rejected(json::serialize(root));
  }
  // A negative id is not something the server issues, but it is an integer and
  // renders unambiguously; rejecting it would be inventing a rule.
  json::object root = valid_state();
  root["tenant_id"] = -1;
  root["bundles"] = json::array{valid_bundle()};
  EXPECT_EQ(onboarding::parse_desired_state(json::serialize(root)).tenant_id, -1);
}

TEST(SyncDesiredStateHostile, SignedBundleFieldsCannotCarryTheDescriptorSeparator) {
  // name, version and format are NUL-separated fields of the signing
  // descriptor. A NUL inside one would make the encoding ambiguous, so a
  // single signature could be made to cover two different bundles.
  for (const char *field : {"name", "version", "format"}) {
    expect_rejected(bundle_with(field, std::string("a\0b", 3)));
  }
}

TEST(SyncDesiredState, SignedBundleFieldsAreTakenVerbatim) {
  // Whitespace, case and punctuation all reach the descriptor unchanged: what
  // is verified is the server's own claim, not a normalised version of it.
  for (const std::string &value : {std::string("Checks-Prod"), std::string("1.0.0+build.7"), std::string(" padded ")}) {
    const onboarding::desired_state state = onboarding::parse_desired_state(bundle_with("name", value));
    ASSERT_EQ(state.bundles.size(), 1u);
    EXPECT_EQ(state.bundles[0].name, value);
  }
}

TEST(SyncDesiredStateHostile, BundleIdCannotEscapeTheCacheDirectory) {
  // The id becomes "<cache>/<id>-<sha16>.zip"; a separator or ".." in it would
  // write verified-but-attacker-chosen bytes anywhere on disk.
  expect_rejected(bundle_with("id", "../../../../etc/cron.d/x"), "cron.d");
  expect_rejected(bundle_with("id", "..\\..\\windows\\system32\\x"));
  expect_rejected(bundle_with("id", "sub/dir"));
  expect_rejected(bundle_with("id", "C:evil"));
  expect_rejected(bundle_with("id", "a..b"));
  expect_rejected(bundle_with("id", ".."));
  expect_rejected(bundle_with("id", "."));
  expect_rejected(bundle_with("id", "id with space"));
  expect_rejected(bundle_with("id", "id\nnewline"));
  expect_rejected(bundle_with("id", std::string("id\0nul", 6)));
  expect_rejected(bundle_with("id", std::string(129, 'b')));
  expect_rejected(bundle_with("id", ""));
}

TEST(SyncDesiredStateHostile, BundleIdAcceptsTheFormsAServerActuallyUses) {
  for (const std::string &id : std::vector<std::string>{"b-good", "1f3c9e4a-7b21-4d5e-9c8a-0b1d2e3f4a5b", "demo_bundle.v2", std::string(128, 'x')}) {
    const onboarding::desired_state state = onboarding::parse_desired_state(bundle_with("id", id));
    ASSERT_EQ(state.bundles.size(), 1u);
    EXPECT_EQ(state.bundles[0].id, id);
  }
}

TEST(SyncDesiredStateHostile, Sha256MustBeExactlySixtyFourHexCharacters) {
  // A short digest used to reach substr(0, 16) and throw std::out_of_range
  // from deep inside the apply path instead of failing the parse cleanly.
  expect_rejected(bundle_with("sha256", "beef"));
  expect_rejected(bundle_with("sha256", hex64('a') + "a"));
  expect_rejected(bundle_with("sha256", std::string(63, 'a')));
  expect_rejected(bundle_with("sha256", std::string(64, 'z')));
  expect_rejected(bundle_with("sha256", std::string(63, 'a') + " "));
  expect_rejected(bundle_with("sha256", ""));
  expect_rejected(bundle_with("sha256", 42));
}

TEST(SyncDesiredStateHostile, Sha256AcceptsEitherCase) {
  const std::string upper = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
  const onboarding::desired_state state = onboarding::parse_desired_state(bundle_with("sha256", upper));
  ASSERT_EQ(state.bundles.size(), 1u);
  EXPECT_EQ(state.bundles[0].sha256, upper) << "case is preserved; verify_bundle compares case-insensitively";
}

TEST(SyncDesiredStateHostile, SignatureMustLookLikeBase64AndBeBounded) {
  expect_rejected(bundle_with("signature", "sig with space"));
  expect_rejected(bundle_with("signature", "sig\nsig"));
  expect_rejected(bundle_with("signature", std::string(513, 'A')));
  expect_rejected(bundle_with("signature", ""));
  EXPECT_NO_THROW(onboarding::parse_desired_state(bundle_with("signature", "YWJjZGVm+/==")));
}

TEST(SyncDesiredStateHostile, BundleUrlMustBeAServerRelativePath) {
  // The url is appended to the pinned mtls base url, so an absolute url (or a
  // CRLF) must not get through.
  expect_rejected(bundle_with("url", "https://evil.example.com/payload.zip"), "evil.example.com");
  expect_rejected(bundle_with("url", "agent/v1/bundles/b-1"));
  expect_rejected(bundle_with("url", "/bundles/b\r\nHost: evil"), "evil");
  expect_rejected(bundle_with("url", "/bundles/b 1"));
  expect_rejected(bundle_with("url", "/bundles/b#frag"));
  expect_rejected(bundle_with("url", "/bundles/\\b"));
  expect_rejected(bundle_with("url", "/bundles/b\x7f"));
  expect_rejected(bundle_with("url", "/" + std::string(1024, 'u')));
  expect_rejected(bundle_with("url", ""));
  EXPECT_NO_THROW(onboarding::parse_desired_state(bundle_with("url", "/agent/v1/bundles/b-1?token=abc%20def")));
}

TEST(SyncDesiredStateHostile, MalformedBundleListFailsInsteadOfLookingEmpty) {
  // "no bundles" is a legitimate desired state that wipes the managed config,
  // so a bundles field we cannot understand must never degrade into one.
  expect_rejected(state_with("bundles", json::object()));
  expect_rejected(state_with("bundles", "all of them"));
  expect_rejected(state_with("bundles", 3));
  expect_rejected(state_with("bundles", json::array{json::value("b1")}));
  expect_rejected(state_with("bundles", json::array{json::value(json::object()), json::value(1)}));
}

TEST(SyncDesiredStateHostile, AbsentOrNullBundlesIsAnEmptySet) {
  EXPECT_TRUE(onboarding::parse_desired_state("{\"state_hash\": \"h\"}").bundles.empty());
  EXPECT_TRUE(onboarding::parse_desired_state(state_with("bundles", json::value())).bundles.empty());
}

TEST(SyncDesiredStateHostile, MergedConfigMustBeAnObject) {
  expect_rejected(state_with("merged_config_json", "{\"modules\": {}}"));
  expect_rejected(state_with("merged_config_json", json::array()));
  expect_rejected(state_with("merged_config_json", 7));
  EXPECT_EQ(onboarding::parse_desired_state(state_with("merged_config_json", json::value())).merged_config_json, "{}");
  EXPECT_EQ(onboarding::parse_desired_state("{\"state_hash\": \"h\"}").merged_config_json, "{}");
}

TEST(SyncDesiredStateHostile, PollIntervalIsClampedToSomethingSurvivable) {
  // A negative or absurd interval used to become a near-infinite sleep once
  // cast to unsigned - a single response could park the agent for good.
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(-1))).next_poll_in_seconds, 60u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(0))).next_poll_in_seconds, 60u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(-9223372036854775807LL))).next_poll_in_seconds, 60u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(9007199254740992LL))).next_poll_in_seconds, 86400u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(86401))).next_poll_in_seconds, 86400u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(86400))).next_poll_in_seconds, 86400u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", json::value(1))).next_poll_in_seconds, 1u);
  EXPECT_EQ(onboarding::parse_desired_state(state_with("next_poll_in_seconds", "30")).next_poll_in_seconds, 60u) << "a non-number is not a hint";
}

TEST(SyncDesiredStateHostile, ParseNextPollIsClampedToo) {
  EXPECT_FALSE(onboarding::parse_next_poll("{\"next_poll_in_seconds\": -5}"));
  EXPECT_FALSE(onboarding::parse_next_poll("{\"next_poll_in_seconds\": 0}"));
  EXPECT_FALSE(onboarding::parse_next_poll("{\"next_poll_in_seconds\": \"30\"}"));
  EXPECT_EQ(onboarding::parse_next_poll("{\"next_poll_in_seconds\": 999999999}").value_or(0), 86400u);
  EXPECT_FALSE(onboarding::parse_next_poll("[]")) << "a non-object body is not a hint";
  EXPECT_FALSE(onboarding::parse_next_poll(""));
}

TEST(SyncDesiredStateHostile, GarbageBodiesAreFatalNotRetryable) {
  expect_rejected("");
  expect_rejected("not json at all");
  expect_rejected("[]");
  expect_rejected("null");
  expect_rejected("\"h1\"");
  expect_rejected("{\"state_hash\": \"h1\"");  // truncated
}

TEST(SyncDesiredStateHostile, PriorityIsBestEffortAndOrdersTheApply) {
  // A missing or non-numeric priority is not fatal (it only decides order),
  // but it must not disturb the ordering of the bundles that do have one.
  json::object low = valid_bundle();
  low["id"] = "low";
  low["priority"] = -50;
  json::object none = valid_bundle();
  none["id"] = "none";
  none.erase("priority");
  json::object text = valid_bundle();
  text["id"] = "text";
  text["priority"] = "high";
  json::object high = valid_bundle();
  high["id"] = "high";
  high["priority"] = 500;

  json::object root = valid_state();
  root["bundles"] = json::array{high, text, none, low};
  const onboarding::desired_state state = onboarding::parse_desired_state(json::serialize(root));
  ASSERT_EQ(state.bundles.size(), 4u);
  EXPECT_EQ(state.bundles[0].id, "low");
  // Ties (0) keep the server's order: "text" came before "none".
  EXPECT_EQ(state.bundles[1].id, "text");
  EXPECT_EQ(state.bundles[2].id, "none");
  EXPECT_EQ(state.bundles[3].id, "high");
}

TEST(SyncDesiredStateHostile, OptionalNameAndVersionAreNotTrustedForAnything) {
  // name/version are only ever reported back, so they stay permissive - but
  // they must not be able to break the report either (see SyncReport).
  const onboarding::desired_state state = onboarding::parse_desired_state(bundle_with("name", "../../etc\r\n\"quoted\""));
  ASSERT_EQ(state.bundles.size(), 1u);
  EXPECT_EQ(state.bundles[0].name, "../../etc\r\n\"quoted\"");
  EXPECT_EQ(onboarding::parse_desired_state(bundle_with("version", 5)).bundles[0].version, "") << "a non-string falls back to empty";
}

// --- Retry-After -------------------------------------------------------------
//
// A single bad header used to translate into a wait of 5 minutes (enrollment)
// or a whole day (sync): strtoul happily accepts "-5" as 18446744073709551611
// and reads "1e9" as 1.

TEST(SyncRetryAfter, AcceptsPlainDelaySeconds) {
  EXPECT_EQ(onboarding::parse_retry_after("0").value_or(999u), 0u);
  EXPECT_EQ(onboarding::parse_retry_after("1").value_or(0), 1u);
  EXPECT_EQ(onboarding::parse_retry_after("120").value_or(0), 120u);
  EXPECT_EQ(onboarding::parse_retry_after("  30  ").value_or(0), 30u) << "header whitespace is not part of the value";
  EXPECT_EQ(onboarding::parse_retry_after("\t7").value_or(0), 7u);
  EXPECT_EQ(onboarding::parse_retry_after("999999999").value_or(0), 999999999u);
}

TEST(SyncRetryAfter, RejectsEverythingItCannotActOn) {
  for (const char *header : {"",
                             " ",
                             "-5",
                             "-1",
                             "+5",
                             "1e9",
                             "1E9",
                             "5s",
                             "5 seconds",
                             "0x10",
                             "1.5",
                             "1,5",
                             " 5 5",
                             "Wed, 21 Oct 2026 07:28:00 GMT",
                             "now",
                             "١٢٣",                      // non-ASCII digits
                             "1000000000",               // ten digits: beyond any sane wait
                             "99999999999999999999"}) {  // would overflow
    EXPECT_FALSE(onboarding::parse_retry_after(header)) << "accepted \"" << header << "\"";
  }
}

// --- merge patch (RFC 7396) --------------------------------------------------

TEST(SyncMergePatch, ObjectsDeepMerge) {
  const json::value target = json::parse("{\"a\": {\"b\": 1}, \"keep\": true}");
  const json::value patch = json::parse("{\"a\": {\"c\": 2}}");
  EXPECT_EQ(json::serialize(onboarding::json_merge_patch(target, patch)), json::serialize(json::parse("{\"a\":{\"b\":1,\"c\":2},\"keep\":true}")));
}

TEST(SyncMergePatch, ScalarsAndArraysReplaceWholesale) {
  const json::value target = json::parse("{\"a\": [1, 2, 3], \"b\": \"old\"}");
  const json::value patch = json::parse("{\"a\": [9], \"b\": \"new\"}");
  EXPECT_EQ(json::serialize(onboarding::json_merge_patch(target, patch)), json::serialize(json::parse("{\"a\":[9],\"b\":\"new\"}")));
}

TEST(SyncMergePatch, NullDeletesKey) {
  const json::value target = json::parse("{\"a\": 1, \"b\": {\"c\": 2, \"d\": 3}}");
  const json::value patch = json::parse("{\"a\": null, \"b\": {\"c\": null}}");
  EXPECT_EQ(json::serialize(onboarding::json_merge_patch(target, patch)), json::serialize(json::parse("{\"b\":{\"d\":3}}")));
}

TEST(SyncMergePatch, NonObjectPatchReplacesTarget) {
  const json::value target = json::parse("{\"a\": 1}");
  EXPECT_EQ(json::serialize(onboarding::json_merge_patch(target, json::value(7))), "7");
}

TEST(SyncMergePatch, PatchOntoNonObjectStartsFresh) {
  const json::value patch = json::parse("{\"a\": 1}");
  EXPECT_EQ(json::serialize(onboarding::json_merge_patch(json::value("scalar"), patch)), json::serialize(json::parse("{\"a\":1}")));
}

// --- INI rendering -----------------------------------------------------------

TEST(SyncRenderIni, RendersSectionsFromNestedObjects) {
  const json::value config = json::parse(
      "{\"modules\": {\"CheckSystem\": \"enabled\"},"
      " \"settings\": {\"NRPE\": {\"server\": {\"port\": 5666, \"ssl\": true}}}}");
  const std::string ini = onboarding::render_ini(config);
  EXPECT_NE(ini.find("[/modules]\nCheckSystem=enabled\n"), std::string::npos) << ini;
  EXPECT_NE(ini.find("[/settings/NRPE/server]\nport=5666\nssl=true\n"), std::string::npos) << ini;
  // Sections are emitted in sorted order: /modules before /settings/...
  EXPECT_LT(ini.find("[/modules]"), ini.find("[/settings/NRPE/server]"));
}

TEST(SyncRenderIni, ArraysBecomeCommaSeparatedLists) {
  const json::value config = json::parse("{\"settings\": {\"log\": {\"levels\": [\"error\", \"warning\", 5]}}}");
  const std::string ini = onboarding::render_ini(config);
  EXPECT_NE(ini.find("levels=error,warning,5"), std::string::npos) << ini;
}

TEST(SyncRenderIni, DeterministicRegardlessOfInsertionOrder) {
  const json::value one = json::parse("{\"b\": {\"y\": 1, \"x\": 2}, \"a\": {\"k\": 3}}");
  const json::value two = json::parse("{\"a\": {\"k\": 3}, \"b\": {\"x\": 2, \"y\": 1}}");
  EXPECT_EQ(onboarding::render_ini(one), onboarding::render_ini(two));
}

TEST(SyncRenderIni, NonObjectThrows) { EXPECT_THROW(onboarding::render_ini(json::value(1)), onboarding::onboarding_error); }

// --- INI rendering: injection ------------------------------------------------
//
// The rendered file is included by the core, so a value that can start a new
// line can enable modules, define external commands or rewrite any setting -
// regardless of what the server meant to send.

TEST(SyncRenderIniInjection, NewlineInAValueCannotOpenANewSection) {
  json::object settings;
  settings["greeting"] = "hello\n[/settings/external scripts/scripts]\nevil=/bin/sh -c id";
  json::object root;
  root["settings"] = settings;
  EXPECT_THROW(onboarding::render_ini(root), onboarding::onboarding_error);
}

TEST(SyncRenderIniInjection, EveryFlavourOfLineBreakIsRejected) {
  for (const std::string &hostile :
       std::vector<std::string>{"a\nb", "a\rb", "a\r\nb", std::string("a\0b", 3), "a\x0b" "b", "a\x0c" "b", "a\x1b" "b", "a\x7f" "b"}) {
    json::object root;
    root["key"] = jstr(hostile);
    EXPECT_THROW(onboarding::render_ini(root), onboarding::onboarding_error) << "accepted a control character in a value";
  }
}

TEST(SyncRenderIniInjection, KeysAndSectionNamesAreCheckedToo) {
  {
    json::object root;
    root["key\nevil"] = "1";
    EXPECT_THROW(onboarding::render_ini(root), onboarding::onboarding_error);
  }
  {
    json::object inner;
    inner["ok"] = "1";
    json::object root;
    root["section\n[/modules]\nEvilModule"] = inner;
    EXPECT_THROW(onboarding::render_ini(root), onboarding::onboarding_error);
  }
  {
    json::object inner;
    inner["key\rx"] = "1";
    json::object root;
    root["settings"] = inner;
    EXPECT_THROW(onboarding::render_ini(root), onboarding::onboarding_error);
  }
}

TEST(SyncRenderIniInjection, ArrayElementsAreCheckedToo) {
  json::object root;
  root["levels"] = json::array{json::value("error"), json::value("warning\nEvilModule=enabled")};
  EXPECT_THROW(onboarding::render_ini(root), onboarding::onboarding_error);
}

TEST(SyncRenderIniInjection, HarmlessPunctuationSurvives) {
  // Only line breaks are dangerous: brackets, semicolons, equals signs, quotes
  // and non-ASCII text all have to render as-is or configuration breaks.
  json::object inner;
  inner["syntax"] = "${status}: ${list} [ok]; a=b \"q\" 'p' \\ /path/to é日本";
  inner["tabbed"] = "a\tb";
  json::object root;
  root["settings"] = inner;
  const std::string ini = onboarding::render_ini(root);
  EXPECT_NE(ini.find("syntax=${status}: ${list} [ok]; a=b \"q\" 'p' \\ /path/to é日本"), std::string::npos) << ini;
  EXPECT_NE(ini.find("tabbed=a\tb"), std::string::npos) << ini;
}

TEST(SyncRenderIni, ScalarTypesRenderWithoutQuotesOrLoss) {
  json::object inner;
  inner["int"] = 5666;
  inner["negative"] = -1;
  inner["big"] = 9007199254740993LL;
  inner["double"] = 0.5;
  inner["round"] = 100.0;
  inner["yes"] = true;
  inner["no"] = false;
  inner["empty"] = "";
  json::object root;
  root["settings"] = inner;
  const std::string ini = onboarding::render_ini(root);
  EXPECT_NE(ini.find("int=5666"), std::string::npos) << ini;
  EXPECT_NE(ini.find("negative=-1"), std::string::npos) << ini;
  EXPECT_NE(ini.find("big=9007199254740993"), std::string::npos) << ini;
  EXPECT_NE(ini.find("yes=true"), std::string::npos) << ini;
  EXPECT_NE(ini.find("no=false"), std::string::npos) << ini;
  EXPECT_NE(ini.find("empty=\n"), std::string::npos) << ini;
  // Doubles must be plain decimal: boost.json's own output would be "5E-1"
  // and "1E2", which nothing that reads this file understands.
  EXPECT_NE(ini.find("double=0.5\n"), std::string::npos) << ini;
  EXPECT_NE(ini.find("round=100\n"), std::string::npos) << ini;
  EXPECT_EQ(ini.find("E-"), std::string::npos) << "scientific notation leaked into the INI: " << ini;
  EXPECT_EQ(ini.find("1E2"), std::string::npos) << "scientific notation leaked into the INI: " << ini;
}

TEST(SyncRenderIni, EmptyAndNullOnlyConfigsRenderJustTheHeader) {
  const std::string header = onboarding::render_ini(json::object());
  EXPECT_NE(header.find("DO NOT EDIT"), std::string::npos);
  EXPECT_EQ(header.find('['), std::string::npos) << header;

  // Merge-patch deletion markers must not leak in as the string "null".
  json::object inner;
  inner["gone"] = json::value();
  json::object root;
  root["settings"] = inner;
  const std::string ini = onboarding::render_ini(root);
  EXPECT_EQ(ini.find("null"), std::string::npos) << ini;
  EXPECT_EQ(ini.find("gone"), std::string::npos) << ini;
}

TEST(SyncRenderIni, DeeplyNestedObjectsBecomeSlashPaths) {
  const json::value config = json::parse("{\"a\": {\"b\": {\"c\": {\"d\": {\"key\": 1}}}}}");
  EXPECT_NE(onboarding::render_ini(config).find("[/a/b/c/d]\nkey=1\n"), std::string::npos);
}

// --- bundle verification -----------------------------------------------------

TEST(SyncVerify, Sha256KnownVector) {
  EXPECT_EQ(onboarding::sha256_hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(SyncVerify, Sha256StreamMatchesOneShot) {
  onboarding::sha256_stream stream;
  stream.update("abc");
  EXPECT_EQ(stream.hex_final(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(SyncVerify, Sha256StreamChunkingDoesNotChangeTheDigest) {
  // The content-hash caller feeds header and file content as separate
  // update()s: any chunking of the same bytes must produce the same digest.
  std::string payload = "ini:[/settings]\nkey=value";
  payload += std::string(100000, 'x');
  onboarding::sha256_stream stream;
  stream.update(payload.substr(0, 1));
  stream.update("");
  stream.update(payload.substr(1, 42));
  stream.update(payload.substr(43));
  EXPECT_EQ(stream.hex_final(), onboarding::sha256_hex(payload));
}

TEST(SyncVerify, Sha256StreamOfNothingIsTheEmptyDigest) {
  onboarding::sha256_stream stream;
  EXPECT_EQ(stream.hex_final(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(SyncVerify, AcceptsAValidSignature) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  std::string error;
  EXPECT_TRUE(onboarding::verify_bundle(public_key_pem(key.get()), payload, descriptor, sign_bundle(key.get(), descriptor), error)) << error;
}

TEST(SyncVerify, RejectsChecksumMismatch) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  std::string error;
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), payload + "tampered", descriptor, sign_bundle(key.get(), descriptor), error));
  EXPECT_NE(error.find("checksum"), std::string::npos);
}

TEST(SyncVerify, RejectsSignatureFromAnotherKey) {
  const pkey_ptr key = generate_ed25519();
  const pkey_ptr other = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  std::string error;
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), payload, descriptor, sign_bundle(other.get(), descriptor), error));
  EXPECT_NE(error.find("signature"), std::string::npos);
}

TEST(SyncVerify, RejectsGarbageSignature) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  std::string error;
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), payload, descriptor_for(payload), "!!!not-base64!!!", error));
}

// --- bundle verification: everything that must NOT verify ---------------------
//
// verify_bundle is the only thing standing between a downloaded zip and the
// configuration this host runs, so each way of getting it wrong gets a case.

TEST(SyncVerifyHostile, Sha256KnownVectors) {
  EXPECT_EQ(onboarding::sha256_hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  EXPECT_EQ(onboarding::sha256_hex(std::string("\0\0\0", 3)), "709e80c88487a2411e1ee4dfb9f22a861492d20c4765150c0c794abd70f8147c");
  EXPECT_EQ(onboarding::sha256_hex(std::string(1000, 'a')).size(), 64u);
}

TEST(SyncVerifyHostile, RejectsASingleFlippedByte) {
  const pkey_ptr key = generate_ed25519();
  std::string payload(256, 'x');
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  const std::string signature = sign_bundle(key.get(), descriptor);
  payload[128] = 'y';
  std::string error;
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), payload, descriptor, signature, error));
  EXPECT_NE(error.find("checksum"), std::string::npos) << error;
}

TEST(SyncVerifyHostile, RejectsATruncatedBundle) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload(256, 'x');
  std::string error;
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), payload.substr(0, 255), descriptor, sign_bundle(key.get(), descriptor), error));
}

TEST(SyncVerifyHostile, RejectsAnEmptyBundleAgainstANonEmptyDigest) {
  const pkey_ptr key = generate_ed25519();
  std::string error;
  const onboarding::bundle_descriptor descriptor = descriptor_for("something");
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), "", descriptor, sign_bundle(key.get(), descriptor), error));
}

TEST(SyncVerifyHostile, AcceptsAnEmptyBundleSignedAsSuch) {
  // Degenerate but legal: an empty bundle has a digest and can be signed.
  const pkey_ptr key = generate_ed25519();
  std::string error;
  const onboarding::bundle_descriptor descriptor = descriptor_for("");
  EXPECT_TRUE(onboarding::verify_bundle(public_key_pem(key.get()), "", descriptor, sign_bundle(key.get(), descriptor), error)) << error;
}

TEST(SyncVerifyHostile, ExpectedDigestIsCaseInsensitiveButNothingElse) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle";
  const std::string pub = public_key_pem(key.get());
  std::string upper = onboarding::sha256_hex(payload);
  std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

  // The integrity comparison is case-insensitive, so an upper-case digest is
  // still this payload's digest - and since the descriptor carries the field
  // verbatim, the signature has to have been made over that same spelling.
  onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  descriptor.sha256_hex = upper;
  const std::string signature = sign_bundle(key.get(), descriptor);
  std::string error;
  EXPECT_TRUE(onboarding::verify_bundle(pub, payload, descriptor, signature, error)) << error;

  // Padding, whitespace or a prefix is not "the same digest".
  for (const std::string &mangled : {" " + upper, upper + "\n", upper.substr(0, 32), std::string()}) {
    onboarding::bundle_descriptor broken = descriptor;
    broken.sha256_hex = mangled;
    EXPECT_FALSE(onboarding::verify_bundle(pub, payload, broken, signature, error)) << mangled;
  }
}

TEST(SyncVerifyHostile, TheDigestIsSignedInTheSpellingItWasAdvertisedIn) {
  // The descriptor takes the response's sha256 field verbatim, so re-spelling
  // it changes the signing bytes even though the integrity check accepts both.
  // Pinned because "normalise it first" is a tempting and breaking cleanup.
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle";
  const onboarding::bundle_descriptor lower = descriptor_for(payload);
  onboarding::bundle_descriptor upper_descriptor = lower;
  std::transform(upper_descriptor.sha256_hex.begin(), upper_descriptor.sha256_hex.end(), upper_descriptor.sha256_hex.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  EXPECT_NE(lower.signing_bytes(), upper_descriptor.signing_bytes());
  std::string error;
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()), payload, upper_descriptor, sign_bundle(key.get(), lower), error));
}

TEST(SyncVerifyHostile, RejectsASignatureOverAnythingButTheDescriptor) {
  // Pins the protocol. Both of these are signatures by the right key over
  // something related to the right bundle, and neither is what v2 signs:
  //   - the raw bundle bytes
  //   - the bare 32-byte SHA-256 digest, which is what the v1 protocol signed
  // The second is the one that matters in practice: it is what an agent that
  // has not been moved to the descriptor produces, and accepting it would
  // silently restore the property v2 exists to remove - a signature that says
  // nothing about *which* bundle the bytes are.
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  const std::string pub = public_key_pem(key.get());
  std::string error;

  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, sign_raw(key.get(), payload), error)) << "signature over the raw bytes";
  EXPECT_NE(error.find("signature"), std::string::npos) << error;

  unsigned char digest[32];
  unsigned int digest_len = 0;
  EVP_Digest(payload.data(), payload.size(), digest, &digest_len, EVP_sha256(), nullptr);
  const std::string raw_digest(reinterpret_cast<const char *>(digest), digest_len);
  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, sign_raw(key.get(), raw_digest), error)) << "v1: signature over the bare digest";
  EXPECT_NE(error.find("signature"), std::string::npos) << error;
}

TEST(SyncVerifyHostile, RejectsSignaturesOfTheWrongShape) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  const std::string pub = public_key_pem(key.get());
  std::string error;

  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, "", error)) << "empty signature";
  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, "=", error));
  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, bytes::base64_encode("short"), error)) << "not 64 bytes";
  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, bytes::base64_encode(std::string(64, '\0')), error)) << "all zero signature";
  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, bytes::base64_encode(std::string(1024, 'A')), error)) << "oversized signature";

  // A valid signature with one flipped bit is still a forgery.
  std::string tampered_raw = sign_bundle(key.get(), descriptor);
  tampered_raw[10] = (tampered_raw[10] == 'A') ? 'B' : 'A';
  EXPECT_FALSE(onboarding::verify_bundle(pub, payload, descriptor, tampered_raw, error));
}

TEST(SyncVerifyHostile, RejectsKeysThatAreNotAnEd25519PublicKey) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  const std::string signature = sign_bundle(key.get(), descriptor);
  std::string error;

  EXPECT_FALSE(onboarding::verify_bundle("", payload, descriptor, signature, error)) << "empty key";
  EXPECT_NE(error.find("public key"), std::string::npos) << error;
  EXPECT_FALSE(onboarding::verify_bundle("not a pem at all", payload, descriptor, signature, error));
  EXPECT_FALSE(
      onboarding::verify_bundle("-----BEGIN PUBLIC KEY-----\nnot base64\n-----END PUBLIC KEY-----\n", payload, descriptor, signature, error));
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(key.get()).substr(0, 40), payload, descriptor, signature, error)) << "truncated PEM";

  // A private key is not a public key, and another algorithm is not Ed25519.
  const std::unique_ptr<BIO, bio_deleter> bio(BIO_new(BIO_s_mem()));
  PEM_write_bio_PrivateKey(bio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr);
  char *data = nullptr;
  const long len = BIO_get_mem_data(bio.get(), &data);
  EXPECT_FALSE(onboarding::verify_bundle(std::string(data, static_cast<std::size_t>(len)), payload, descriptor, signature, error)) << "private key PEM";

  const pkey_ptr rsa = generate_rsa();
  ASSERT_TRUE(rsa);
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(rsa.get()), payload, descriptor, signature, error)) << "RSA key with an Ed25519 signature";
}

TEST(SyncVerifyHostile, TheWrongKeyOfTheRightTypeIsStillTheWrongKey) {
  // The bundle signing key is per tenant: a valid bundle from another tenant
  // (or a re-signed one) must not verify here.
  const pkey_ptr ours = generate_ed25519();
  const pkey_ptr theirs = generate_ed25519();
  const std::string payload = "bundle-bytes-here";
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  std::string error;
  EXPECT_FALSE(onboarding::verify_bundle(public_key_pem(ours.get()), payload, descriptor, sign_bundle(theirs.get(), descriptor), error));
  EXPECT_TRUE(onboarding::verify_bundle(public_key_pem(theirs.get()), payload, descriptor, sign_bundle(theirs.get(), descriptor), error)) << error;
}

TEST(SyncVerifyHostile, VerifiesLargeBundlesToo) {
  const pkey_ptr key = generate_ed25519();
  const std::string payload(4u * 1024u * 1024u, 'z');
  const onboarding::bundle_descriptor descriptor = descriptor_for(payload);
  std::string error;
  EXPECT_TRUE(onboarding::verify_bundle(public_key_pem(key.get()), payload, descriptor, sign_bundle(key.get(), descriptor), error)) << error;
}

// --- the bundle signing descriptor -------------------------------------------
//
// These mirror the server's own tests (fleet_core::bundlesig): if the two
// encodings ever disagree, nothing this host is sent will verify.

TEST(SyncDescriptor, CarriesTheVersionPrefix) {
  // The prefix is what makes a future shape change a verification failure
  // rather than a silent reinterpretation, so it is worth pinning literally.
  const std::string bytes = descriptor_for("payload").signing_bytes();
  EXPECT_EQ(bytes.compare(0, 28, "nsclient-fleet/bundle-sig/v2"), 0) << bytes.substr(0, 40);
}

TEST(SyncDescriptor, IsTheDocumentedByteSequence) {
  onboarding::bundle_descriptor descriptor;
  descriptor.tenant_id = 7;
  descriptor.bundle_id = "01J0A";
  descriptor.name = "checks";
  descriptor.version = "1.0.0";
  descriptor.format = "plain";
  descriptor.sha256_hex = "ab";
  const std::string expected = std::string("nsclient-fleet/bundle-sig/v2") + '\0' + "7" + '\0' + "01J0A" + '\0' + "checks" + '\0' +
                               "1.0.0" + '\0' + "plain" + '\0' + "ab";
  EXPECT_EQ(descriptor.signing_bytes(), expected);
}

TEST(SyncDescriptor, EveryFieldChangesTheSigningBytes) {
  const onboarding::bundle_descriptor base = descriptor_for("payload");
  const std::string bytes = base.signing_bytes();

  onboarding::bundle_descriptor other_tenant = base;
  other_tenant.tenant_id = 8;
  onboarding::bundle_descriptor other_id = base;
  other_id.bundle_id = "01J0B";
  onboarding::bundle_descriptor other_name = base;
  other_name.name = "secrets";
  onboarding::bundle_descriptor other_version = base;
  other_version.version = "1.0.1";
  onboarding::bundle_descriptor other_format = base;
  other_format.format = "enc-v1";
  onboarding::bundle_descriptor other_digest = base;
  other_digest.sha256_hex = onboarding::sha256_hex("something else");

  for (const onboarding::bundle_descriptor &other : {other_tenant, other_id, other_name, other_version, other_format, other_digest}) {
    EXPECT_NE(bytes, other.signing_bytes());
  }
}

TEST(SyncDescriptor, FieldsCannotBeRunTogether) {
  // The NUL separator is what stops ("ab", "c") and ("a", "bc") colliding -
  // i.e. one signature covering two different bundles.
  onboarding::bundle_descriptor left = descriptor_for("payload");
  left.name = "ab";
  left.version = "c";
  onboarding::bundle_descriptor right = left;
  right.name = "a";
  right.version = "bc";
  EXPECT_NE(left.signing_bytes(), right.signing_bytes());
}

TEST(SyncDescriptor, RendersTheTenantIdAsPlainDecimal) {
  // Not through a stringstream: a global locale with digit grouping would
  // render 1234 as "1,234" and silently break every signature on the host.
  onboarding::bundle_descriptor descriptor;
  descriptor.tenant_id = 1234567;
  const std::string bytes = descriptor.signing_bytes();
  EXPECT_NE(bytes.find("1234567"), std::string::npos) << bytes;
  EXPECT_EQ(bytes.find(','), std::string::npos) << bytes;

  descriptor.tenant_id = std::numeric_limits<long long>::min();
  EXPECT_NE(descriptor.signing_bytes().find("-9223372036854775808"), std::string::npos) << "LLONG_MIN cannot be negated";
  descriptor.tenant_id = 0;
  EXPECT_NE(descriptor.signing_bytes().find(std::string(1, '\0') + "0" + '\0'), std::string::npos) << "zero is a digit, not an empty field";
}

TEST(SyncDescriptor, DescribeBundleTakesTheResponseFieldsVerbatim) {
  onboarding::bundle_info bundle;
  bundle.id = "01J0A";
  bundle.name = "checks";
  bundle.version = "1.0.0";
  bundle.format = "enc-v1";
  bundle.sha256 = onboarding::sha256_hex("payload");
  bundle.priority = 42;
  const onboarding::bundle_descriptor descriptor = onboarding::describe_bundle(7, bundle);

  EXPECT_EQ(descriptor.tenant_id, 7);
  EXPECT_EQ(descriptor.bundle_id, bundle.id);
  EXPECT_EQ(descriptor.name, bundle.name);
  EXPECT_EQ(descriptor.version, bundle.version);
  EXPECT_EQ(descriptor.format, bundle.format);
  EXPECT_EQ(descriptor.sha256_hex, bundle.sha256);

  // Priority is deliberately outside the descriptor: it belongs to a group
  // assignment, and the same bundle legitimately carries different priorities
  // in different groups, so signing it would make one of them unverifiable.
  onboarding::bundle_info reprioritised = bundle;
  reprioritised.priority = 7;
  EXPECT_EQ(descriptor.signing_bytes(), onboarding::describe_bundle(7, reprioritised).signing_bytes());
}

// --- transport error classification ------------------------------------------

TEST(SyncTransportErrors, CertificateRequiredMeansIdentityRejected) {
  // The exact wrapped form the HTTP client produces: the connection prefix
  // must not shadow the TLS alert into the "network" bucket.
  const onboarding::transport_error_info info =
      onboarding::classify_transport_error("Failed to connect to localhost:8443: tlsv13 alert certificate required (SSL routines)");
  EXPECT_EQ(info.kind, onboarding::transport_error_kind::tls_identity);
  EXPECT_NE(info.advice.find("re-enroll"), std::string::npos);
}

TEST(SyncTransportErrors, BadCertificateAndUnknownCaAreIdentity) {
  EXPECT_EQ(onboarding::classify_transport_error("sslv3 alert bad certificate").kind, onboarding::transport_error_kind::tls_identity);
  EXPECT_EQ(onboarding::classify_transport_error("tlsv1 alert unknown ca (SSL routines)").kind, onboarding::transport_error_kind::tls_identity);
}

TEST(SyncTransportErrors, VerifyFailureIsServerTrust) {
  const onboarding::transport_error_info info = onboarding::classify_transport_error("certificate verify failed (SSL routines)");
  EXPECT_EQ(info.kind, onboarding::transport_error_kind::tls_server_trust);
  EXPECT_NE(info.advice.find("pinned"), std::string::npos);
}

TEST(SyncTransportErrors, ConnectionProblemsAreNetwork) {
  EXPECT_EQ(onboarding::classify_transport_error("Failed to connect to fleet.example.com:8443: Connection refused").kind,
            onboarding::transport_error_kind::network);
  EXPECT_EQ(onboarding::classify_transport_error("Failed to resolve fleet.example.com:8443: Host not found").kind,
            onboarding::transport_error_kind::network);
  EXPECT_EQ(onboarding::classify_transport_error("No connection could be made because the target machine actively refused it").kind,
            onboarding::transport_error_kind::network);
}

TEST(SyncTransportErrors, GenericTlsFailure) {
  EXPECT_EQ(onboarding::classify_transport_error("alert handshake failure (SSL routines)").kind, onboarding::transport_error_kind::tls_other);
}

TEST(SyncTransportErrors, UnknownHasNoAdvice) {
  const onboarding::transport_error_info info = onboarding::classify_transport_error("something completely different");
  EXPECT_EQ(info.kind, onboarding::transport_error_kind::unknown);
  EXPECT_TRUE(info.advice.empty());
}

TEST(SyncTransportErrors, ClassificationIsCaseInsensitiveAndEmptySafe) {
  EXPECT_EQ(onboarding::classify_transport_error("TLSV13 ALERT CERTIFICATE REQUIRED").kind, onboarding::transport_error_kind::tls_identity);
  EXPECT_EQ(onboarding::classify_transport_error("Certificate Verify Failed").kind, onboarding::transport_error_kind::tls_server_trust);
  EXPECT_EQ(onboarding::classify_transport_error("Connection Timed Out").kind, onboarding::transport_error_kind::network);
  const onboarding::transport_error_info empty = onboarding::classify_transport_error("");
  EXPECT_EQ(empty.kind, onboarding::transport_error_kind::unknown);
  EXPECT_TRUE(empty.advice.empty());
}

TEST(SyncTransportErrors, AnIdentityProblemOutranksTheConnectionWrapper) {
  // Every TLS failure arrives wrapped in "Failed to connect to host:port: ..."
  // which itself matches the network patterns; the actionable classification
  // has to win or the operator is told to "wait for the network".
  EXPECT_EQ(onboarding::classify_transport_error("Failed to connect to fleet:8443: timed out, tlsv13 alert certificate required").kind,
            onboarding::transport_error_kind::tls_identity);
  EXPECT_EQ(onboarding::classify_transport_error("Failed to connect to fleet:8443: connection reset, certificate verify failed").kind,
            onboarding::transport_error_kind::tls_server_trust);
  EXPECT_EQ(onboarding::classify_transport_error("Failed to connect to fleet:8443: connection refused (handshake never started)").kind,
            onboarding::transport_error_kind::tls_other)
      << "a message naming the handshake is a TLS problem, not a plain network one";
}

TEST(SyncTransportErrors, EveryClassifiedKindCarriesActionableAdvice) {
  for (const std::string message : {"tlsv13 alert certificate required", "certificate verify failed", "alert handshake failure", "connection refused"}) {
    const onboarding::transport_error_info info = onboarding::classify_transport_error(message);
    EXPECT_NE(info.kind, onboarding::transport_error_kind::unknown) << message;
    EXPECT_FALSE(info.advice.empty()) << message;
  }
}

// --- certificate lifecycle ---------------------------------------------------

TEST(SyncCert, DaysUntilExpiry) {
  const long days = onboarding::days_until_expiry(make_cert_expiring_in(30));
  EXPECT_GE(days, 29);
  EXPECT_LE(days, 30);
}

TEST(SyncCert, ExpiredCertIsNegative) { EXPECT_LT(onboarding::days_until_expiry(make_cert_expiring_in(-10)), 0); }

TEST(SyncCert, ACertExpiredLessThanADayAgoIsStillNegative) {
  // ASN1_TIME_diff reports this as days=0 with negative seconds. Returning the
  // day count as-is made it 0 - the same answer as "expires later today" - so
  // an already-expired certificate read as merely urgent, and any "< 0" test
  // stayed false for the whole first day of expiry.
  EXPECT_LT(onboarding::days_until_expiry(make_cert_expiring_in_seconds(-3600)), 0) << "expired an hour ago";
  EXPECT_LT(onboarding::days_until_expiry(make_cert_expiring_in_seconds(-60)), 0) << "expired a minute ago";
}

TEST(SyncCert, ACertValidForLessThanADayIsNotNegative) {
  // The other side of the same rounding: still valid must never read as expired.
  EXPECT_EQ(onboarding::days_until_expiry(make_cert_expiring_in_seconds(23 * 3600)), 0);
  EXPECT_EQ(onboarding::days_until_expiry(make_cert_expiring_in_seconds(60)), 0);
}

TEST(SyncCert, GarbagePemThrows) { EXPECT_THROW(onboarding::days_until_expiry("not a pem"), onboarding::onboarding_error); }

// days_until_expiry drives renewal: a certificate it cannot read must be a
// hard error (the caller logs and skips renewal) and never a "0 days left"
// that triggers a renewal storm, nor a huge number that never renews.
TEST(SyncCertHostile, UnreadableCertificatesThrowRatherThanGuess) {
  EXPECT_THROW(onboarding::days_until_expiry(""), onboarding::onboarding_error);
  EXPECT_THROW(onboarding::days_until_expiry("   "), onboarding::onboarding_error);
  EXPECT_THROW(onboarding::days_until_expiry("-----BEGIN CERTIFICATE-----\nnot base64\n-----END CERTIFICATE-----\n"), onboarding::onboarding_error);
  EXPECT_THROW(onboarding::days_until_expiry("-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----\n"), onboarding::onboarding_error);
  EXPECT_THROW(onboarding::days_until_expiry(make_cert_expiring_in(30).substr(0, 60)), onboarding::onboarding_error) << "truncated PEM";
  // A private key is a valid PEM, just not a certificate.
  const pkey_ptr key = generate_ed25519();
  const std::unique_ptr<BIO, bio_deleter> bio(BIO_new(BIO_s_mem()));
  PEM_write_bio_PrivateKey(bio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr);
  char *data = nullptr;
  const long len = BIO_get_mem_data(bio.get(), &data);
  EXPECT_THROW(onboarding::days_until_expiry(std::string(data, static_cast<std::size_t>(len))), onboarding::onboarding_error);
}

TEST(SyncCertHostile, ExpiryBoundariesAroundTheRenewalThreshold) {
  // The sync loop renews at <= 14 days, so the sign and the boundary matter.
  EXPECT_LE(onboarding::days_until_expiry(make_cert_expiring_in(13)), 13);
  EXPECT_GE(onboarding::days_until_expiry(make_cert_expiring_in(13)), 12);
  EXPECT_GE(onboarding::days_until_expiry(make_cert_expiring_in(3650)), 3649) << "a long lived cert must not look expiring";
  EXPECT_LT(onboarding::days_until_expiry(make_cert_expiring_in(-3650)), 0);
  // Expiring within the hour is "0 days", not "already expired".
  EXPECT_EQ(onboarding::days_until_expiry(make_cert_expiring_in(0)), 0);
}

TEST(SyncCertHostile, IgnoresTrailingGarbageAfterTheCertificate) {
  // PEM readers stop at END CERTIFICATE; a server appending anything after it
  // must not change what we read (or make us throw on a good certificate).
  const std::string cert = make_cert_expiring_in(30);
  EXPECT_GE(onboarding::days_until_expiry(cert + "trailing junk\n"), 29);
}

namespace {
// parse_renew_response hands a refused signing-key rotation back through an
// out-parameter instead of throwing, because the rest of the response is
// certificate material the host needs. Most cases below do not exercise that,
// so wrap the parameter away; refusal_of() is for the ones that do.
onboarding::enrolled_identity renew(const std::string &body, const onboarding::identity &fresh = onboarding::identity(),
                                    const onboarding::enrolled_identity &current = onboarding::enrolled_identity()) {
  std::string refused;
  const onboarding::enrolled_identity result = onboarding::parse_renew_response(body, fresh, current, refused);
  EXPECT_EQ(refused, "") << "unexpected signing-key refusal";
  return result;
}

std::string refusal_of(const std::string &body, const onboarding::enrolled_identity &current, onboarding::enrolled_identity *renewed = nullptr) {
  std::string refused;
  const onboarding::enrolled_identity result = onboarding::parse_renew_response(body, onboarding::identity(), current, refused);
  if (renewed != nullptr) *renewed = result;
  return refused;
}
}  // namespace

TEST(SyncRenew, KeepsUrlsAndSwapsMaterial) {
  onboarding::enrolled_identity current;
  current.private_key_pem = "OLD-KEY";
  current.cert_pem = "OLD-CERT";
  // Unchanged: a *rotation* needs the old key's endorsement, which the signing
  // key cases below cover; this one is about the rest of the material.
  current.bundle_signing_pub_pem = "NEW-BUNDLE-KEY";
  current.server_url = "https://api.example.com";
  current.mtls_url = "https://mtls.example.com";
  onboarding::identity fresh;
  fresh.private_key_pem = "NEW-KEY";
  const std::string body =
      "{\"cert_pem\": \"NEW-CERT\", \"ca_pem\": \"NEW-CA\", \"bundle_signing_pub_pem\": \"NEW-BUNDLE-KEY\","
      " \"mtls_server_cert_pem\": \"NEW-MTLS-CERT\"}";
  const onboarding::enrolled_identity renewed = renew(body, fresh, current);
  EXPECT_EQ(renewed.private_key_pem, "NEW-KEY");
  EXPECT_EQ(renewed.cert_pem, "NEW-CERT");
  EXPECT_EQ(renewed.ca_pem, "NEW-CA");
  EXPECT_EQ(renewed.bundle_signing_pub_pem, "NEW-BUNDLE-KEY");
  EXPECT_EQ(renewed.mtls_server_cert_pem, "NEW-MTLS-CERT");
  EXPECT_EQ(renewed.server_url, "https://api.example.com");
  EXPECT_EQ(renewed.mtls_url, "https://mtls.example.com");
}

TEST(SyncRenew, MissingFieldThrows) {
  EXPECT_THROW(renew("{\"cert_pem\": \"C\"}"),
               onboarding::onboarding_error);
}

// A renewal response replaces this host's whole identity, so a partial or
// malformed one must be rejected outright - the caller then keeps the existing
// (still valid) certificate rather than saving something unusable.
TEST(SyncRenewHostile, EveryRequiredFieldIsRequired) {
  json::object full;
  full["cert_pem"] = "NEW-CERT";
  full["ca_pem"] = "NEW-CA";
  full["bundle_signing_pub_pem"] = "NEW-BUNDLE-KEY";
  full["mtls_server_cert_pem"] = "NEW-MTLS-CERT";
  // The signing key the body carries is the one this host already has, so
  // nothing here turns on the rotation rule.
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = "NEW-BUNDLE-KEY";
  ASSERT_NO_THROW(renew(json::serialize(full), onboarding::identity(), current));

  for (const char *field : {"cert_pem", "ca_pem", "bundle_signing_pub_pem", "mtls_server_cert_pem"}) {
    json::object missing = full;
    missing.erase(field);
    EXPECT_THROW(renew(json::serialize(missing), onboarding::identity(), current), onboarding::onboarding_error)
        << "accepted a response without " << field;

    for (const json::value bad : {json::value(""), json::value(), json::value(42), json::value(json::object())}) {
      json::object wrong = full;
      wrong[field] = bad;
      EXPECT_THROW(renew(json::serialize(wrong), onboarding::identity(), current), onboarding::onboarding_error)
          << "accepted " << json::serialize(bad) << " as " << field;
    }
  }
}

TEST(SyncRenewHostile, MalformedBodiesThrow) {
  for (const std::string body : {std::string(""), std::string("not json"), std::string("[]"), std::string("null"), std::string("{")}) {
    EXPECT_THROW(renew(body), onboarding::onboarding_error);
  }
}

TEST(SyncRenewHostile, TheServerCannotMoveUsToAnotherServer) {
  // Only certificate material is renewable: a renewal response that tries to
  // redirect the agent (server_url / mtls_url) must be ignored, or a
  // compromised renewal endpoint could hand the host to someone else.
  onboarding::enrolled_identity current;
  current.private_key_pem = "OLD-KEY";
  current.bundle_signing_pub_pem = "K";
  current.server_url = "https://api.example.com";
  current.mtls_url = "https://mtls.example.com";
  onboarding::identity fresh;
  fresh.private_key_pem = "NEW-KEY";
  const std::string body =
      "{\"cert_pem\": \"C\", \"ca_pem\": \"CA\", \"bundle_signing_pub_pem\": \"K\", \"mtls_server_cert_pem\": \"M\","
      " \"server_url\": \"https://evil.example.com\", \"mtls_url\": \"https://evil.example.com\", \"private_key_pem\": \"ATTACKER-KEY\"}";
  const onboarding::enrolled_identity renewed = renew(body, fresh, current);
  EXPECT_EQ(renewed.server_url, "https://api.example.com");
  EXPECT_EQ(renewed.mtls_url, "https://mtls.example.com");
  EXPECT_EQ(renewed.private_key_pem, "NEW-KEY") << "the key must come from our own CSR, never from the response";
}

// ---------------------------------------------------------------------------
// The bundle signing key is the one thing in a renewal response the server is
// not supposed to be able to choose: bundles are signed offline precisely so a
// compromised server cannot forge one. A renewal arrives over the pinned mTLS
// channel, so it is authenticated - by the server, which is the authority in
// question. A rotation is therefore only accepted when the key being replaced
// endorsed its replacement.
// ---------------------------------------------------------------------------

namespace {
std::string renew_body(const std::string &signing_key, const std::string &signature = std::string()) {
  json::object root;
  root["cert_pem"] = "NEW-CERT";
  root["ca_pem"] = "NEW-CA";
  root["bundle_signing_pub_pem"] = signing_key;
  root["mtls_server_cert_pem"] = "NEW-MTLS-CERT";
  if (!signature.empty()) root["bundle_signing_pub_sig"] = signature;
  return json::serialize(root);
}
}  // namespace

TEST(SyncRenewSigningKey, AnUnchangedKeyNeedsNoEndorsement) {
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = "THE-KEY";
  const onboarding::enrolled_identity renewed = renew(renew_body("THE-KEY"), onboarding::identity(), current);
  EXPECT_EQ(renewed.bundle_signing_pub_pem, "THE-KEY");
}

TEST(SyncRenewSigningKey, AnUnsignedRotationIsRefused) {
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = "THE-KEY";
  onboarding::enrolled_identity renewed;
  const std::string refused = refusal_of(renew_body("SOMEONE-ELSES-KEY"), current, &renewed);
  EXPECT_NE(refused, "");
  EXPECT_EQ(renewed.bundle_signing_pub_pem, "THE-KEY");
}

// Refusing the key must not refuse the renewal. Throwing here dropped the new
// certificate, the CA and the server pin with it, so a host facing a server
// that got the rotation wrong stopped renewing and fell off the fleet when its
// certificate expired - while the message said only the key was kept.
TEST(SyncRenewSigningKey, ARefusedRotationStillTakesTheCertificateMaterial) {
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = "THE-KEY";
  current.cert_pem = "OLD-CERT";
  current.ca_pem = "OLD-CA";
  current.mtls_server_cert_pem = "OLD-MTLS-CERT";
  onboarding::identity fresh;
  fresh.private_key_pem = "OUR-NEW-KEY";

  std::string refused;
  const onboarding::enrolled_identity renewed = onboarding::parse_renew_response(renew_body("SOMEONE-ELSES-KEY"), fresh, current, refused);

  EXPECT_NE(refused, "") << "the rotation must still be reported";
  EXPECT_EQ(renewed.bundle_signing_pub_pem, "THE-KEY") << "the signing key is the one thing not taken";
  EXPECT_EQ(renewed.cert_pem, "NEW-CERT");
  EXPECT_EQ(renewed.ca_pem, "NEW-CA");
  EXPECT_EQ(renewed.mtls_server_cert_pem, "NEW-MTLS-CERT");
  EXPECT_EQ(renewed.private_key_pem, "OUR-NEW-KEY");
}

// A PEM is not a key: the same Ed25519 key re-serialised with different line
// wrapping, or with a trailing newline added or lost, is not a rotation and
// must not be refused as one.
TEST(SyncRenewSigningKey, ReserialisingTheSameKeyIsNotARotation) {
  const pkey_ptr key = generate_ed25519();
  const std::string pem = public_key_pem(key.get());
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = pem;

  std::string rewrapped = pem;
  while (!rewrapped.empty() && rewrapped.back() == '\n') rewrapped.pop_back();
  ASSERT_NE(rewrapped, pem) << "expected the PEM to end in a newline";
  const std::string crlf = boost::algorithm::replace_all_copy(pem, "\n", "\r\n");

  for (const std::string &variant : {rewrapped, crlf, pem + "\n"}) {
    onboarding::enrolled_identity renewed;
    EXPECT_EQ(refusal_of(renew_body(variant), current, &renewed), "") << "refused a re-serialisation of the key it already has";
    EXPECT_TRUE(onboarding::same_public_key(renewed.bundle_signing_pub_pem, pem));
  }
}

TEST(SyncRenewSigningKey, ARotationSignedByTheOldKeyIsAccepted) {
  const pkey_ptr old_key = generate_ed25519();
  const pkey_ptr new_key = generate_ed25519();
  const std::string new_pem = public_key_pem(new_key.get());
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = public_key_pem(old_key.get());

  const onboarding::enrolled_identity renewed =
      renew(renew_body(new_pem, sign_raw(old_key.get(), new_pem)), onboarding::identity(), current);

  EXPECT_EQ(renewed.bundle_signing_pub_pem, new_pem);
}

TEST(SyncRenewSigningKey, ARotationSignedByTheNewKeyIsRefused) {
  // Self-endorsement proves nothing: anyone able to generate a key can do it.
  const pkey_ptr old_key = generate_ed25519();
  const pkey_ptr new_key = generate_ed25519();
  const std::string new_pem = public_key_pem(new_key.get());
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = public_key_pem(old_key.get());

  onboarding::enrolled_identity renewed;
  EXPECT_NE(refusal_of(renew_body(new_pem, sign_raw(new_key.get(), new_pem)), current, &renewed), "");
  EXPECT_EQ(renewed.bundle_signing_pub_pem, current.bundle_signing_pub_pem);
}

TEST(SyncRenewSigningKey, AnEndorsementOverSomethingElseIsRefused) {
  // The signature has to cover the key being installed, not just verify.
  const pkey_ptr old_key = generate_ed25519();
  const pkey_ptr new_key = generate_ed25519();
  const std::string new_pem = public_key_pem(new_key.get());
  onboarding::enrolled_identity current;
  current.bundle_signing_pub_pem = public_key_pem(old_key.get());

  onboarding::enrolled_identity renewed;
  EXPECT_NE(refusal_of(renew_body(new_pem, sign_raw(old_key.get(), "something else")), current, &renewed), "");
  EXPECT_EQ(renewed.bundle_signing_pub_pem, current.bundle_signing_pub_pem);
}

// A host with no signing key has nothing to check a new one against, so a
// renewal is not where it gets one: whoever answered that renewal would be
// choosing the key that verifies every bundle from then on - exactly the
// authority the offline key exists to keep away from the server. Enrollment is
// where a key is adopted, by an operator who holds it.
TEST(SyncRenewSigningKey, AHostWithNoKeyDoesNotGetOneFromARenewal) {
  onboarding::enrolled_identity current;
  onboarding::enrolled_identity renewed;
  const std::string refused = refusal_of(renew_body("FIRST-KEY"), current, &renewed);
  EXPECT_NE(refused, "");
  EXPECT_EQ(renewed.bundle_signing_pub_pem, "") << "a renewal must not install the first signing key";
  EXPECT_EQ(renewed.cert_pem, "NEW-CERT") << "the certificate is still renewed";
}

TEST(SyncVerifyEd25519, VerifiesADetachedSignature) {
  const pkey_ptr key = generate_ed25519();
  std::string error;
  EXPECT_TRUE(onboarding::verify_ed25519(public_key_pem(key.get()), "hello", sign_raw(key.get(), "hello"), error)) << error;
  EXPECT_FALSE(onboarding::verify_ed25519(public_key_pem(key.get()), "hello!", sign_raw(key.get(), "hello"), error));
  EXPECT_FALSE(onboarding::verify_ed25519(public_key_pem(key.get()), "hello", "not base64 !!!", error));
  EXPECT_FALSE(onboarding::verify_ed25519("not a key", "hello", sign_raw(key.get(), "hello"), error));
}

// --- state report payload ---------------------------------------------------

TEST(SyncReport, BuildStateReport) {
  std::vector<onboarding::installed_bundle> bundles;
  bundles.push_back({"b1", "1.0"});
  std::map<std::string, std::string> tags;
  tags["os"] = "windows";
  const json::object root = json::parse(onboarding::build_state_report(std::string("h1"), bundles, {"oops"}, tags, false)).as_object();
  EXPECT_EQ(root.at("applied_state_hash").as_string(), "h1");
  EXPECT_EQ(root.at("bundles_installed").as_array().at(0).as_object().at("id").as_string(), "b1");
  EXPECT_EQ(root.at("errors").as_array().at(0).as_string(), "oops");
  EXPECT_EQ(root.at("reported_tags").as_object().at("os").as_string(), "windows");
}

TEST(SyncReport, OmitsHashAfterFailedApply) {
  const json::object root = json::parse(onboarding::build_state_report(boost::none, {}, {}, {}, false)).as_object();
  EXPECT_EQ(root.if_contains("applied_state_hash"), nullptr);
}

TEST(SyncReport, ReportsWhetherLocalConfigurationOutranksTheFleet) {
  // Always present, both ways round: the server distinguishes "no local
  // overrides" from an older agent that says nothing at all.
  const json::object without = json::parse(onboarding::build_state_report(boost::none, {}, {}, {}, false)).as_object();
  ASSERT_NE(without.if_contains("local_config_present"), nullptr);
  EXPECT_FALSE(without.at("local_config_present").as_bool());

  const json::object with = json::parse(onboarding::build_state_report(boost::none, {}, {}, {}, true)).as_object();
  EXPECT_TRUE(with.at("local_config_present").as_bool());
}

TEST(SyncReport, SaysTheHostOverrideIsAppliedLast) {
  // Every report, whatever else it carries: the server warns about a host
  // override on any agent that does not say this.
  const json::object root = json::parse(onboarding::build_state_report(boost::none, {}, {}, {}, false)).as_object();
  ASSERT_NE(root.if_contains("host_override_last"), nullptr);
  EXPECT_TRUE(root.at("host_override_last").as_bool());
}

TEST(SyncReport, LocalConfigFlagCarriesNoConfigurationContent) {
  // The point of the flag is that the server learns a host is partly
  // self-managed without the agent uploading configuration that routinely
  // holds passwords. Guard the payload, not just the boolean.
  std::map<std::string, std::string> tags;
  tags["os"] = "linux";
  const std::string payload = onboarding::build_state_report(std::string("h1"), {}, {}, tags, true, std::string(64, 'a'));
  const json::object root = json::parse(payload).as_object();
  // Exactly the members the report is allowed to have.
  for (const auto &member : root) {
    const std::string name(member.key());
    EXPECT_TRUE(name == "applied_state_hash" || name == "bundles_installed" || name == "errors" || name == "reported_tags" ||
                name == "local_config_present" || name == "facts_hash" || name == "host_override_last")
        << "unexpected member in the state report: " << name;
  }
  EXPECT_EQ(root.size(), 7u);
  EXPECT_TRUE(root.at("local_config_present").as_bool());
}

// --- facts --------------------------------------------------------------------

TEST(SyncReport, CarriesTheFactsHashNotTheDocument) {
  const std::string hash = onboarding::sha256_hex("{\"os\":{\"family\":\"linux\"}}");
  const std::string payload = onboarding::build_state_report(boost::none, {}, {}, {}, false, hash);
  const json::object root = json::parse(payload).as_object();
  EXPECT_EQ(root.at("facts_hash").as_string(), hash);
  EXPECT_EQ(payload.find("family"), std::string::npos) << "the report carries the hash, never the document";
}

TEST(SyncReport, OmitsTheFactsHashWhenThereIsNone) {
  const json::object root = json::parse(onboarding::build_state_report(boost::none, {}, {}, {}, false)).as_object();
  EXPECT_EQ(root.if_contains("facts_hash"), nullptr);
}

TEST(SyncFacts, UploadSplicesTheDocumentByteForByte) {
  // A number spelt the way the core's renderer spells it, which a JSON
  // library round trip would be free to re-spell. The hash covers these
  // exact bytes, so they must reach the server untouched.
  const std::string document = "{\"hardware\":{\"memory_bytes\":17179869184,\"ratio\":0.5},\"os\":{\"family\":\"linux\"}}";
  const std::string hash = onboarding::sha256_hex(document);
  const std::string body = onboarding::build_facts_upload(hash, "2026-09-25T10:00:00Z", document);
  EXPECT_EQ(body, "{\"collected_at\":\"2026-09-25T10:00:00Z\",\"facts\":" + document + ",\"facts_hash\":\"" + hash + "\"}");
  const json::object root = json::parse(body).as_object();
  EXPECT_EQ(root.at("facts_hash").as_string(), hash);
  EXPECT_EQ(root.at("facts").as_object().at("os").as_object().at("family").as_string(), "linux");
}

TEST(SyncFacts, UploadOfTheEmptyDocument) {
  const std::string body = onboarding::build_facts_upload(onboarding::sha256_hex("{}"), "2026-09-25T10:00:00Z", "{}");
  const json::object root = json::parse(body).as_object();
  EXPECT_TRUE(root.at("facts").as_object().empty());
  EXPECT_EQ(root.at("facts_hash").as_string(), "44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a");
}

TEST(SyncFacts, UploadLeavesOutAnUnknownCollectionTime) {
  const json::object root = json::parse(onboarding::build_facts_upload(std::string(64, 'a'), "", "{}")).as_object();
  EXPECT_EQ(root.if_contains("collected_at"), nullptr);
  EXPECT_EQ(root.size(), 2u);
}

TEST(SyncFacts, UploadEscapesTheScalars) {
  const std::string body = onboarding::build_facts_upload("h\"x", "t\"\n", "{}");
  json::object root;
  ASSERT_NO_THROW(root = json::parse(body).as_object()) << body;
  EXPECT_EQ(root.at("facts_hash").as_string(), "h\"x");
  EXPECT_EQ(root.at("collected_at").as_string(), "t\"\n");
}

TEST(SyncFacts, UploadRefusesSomethingThatIsNotAnObject) {
  EXPECT_THROW(onboarding::build_facts_upload("h", "t", ""), onboarding::onboarding_error);
  EXPECT_THROW(onboarding::build_facts_upload("h", "t", "[]"), onboarding::onboarding_error);
  EXPECT_THROW(onboarding::build_facts_upload("h", "t", "null"), onboarding::onboarding_error);
}

TEST(SyncFacts, ThePollCarriesWhatTheAgentHolds) {
  const std::string facts(64, 'f');
  EXPECT_EQ(onboarding::desired_state_path("", ""), "/agent/v1/desired-state");
  EXPECT_EQ(onboarding::desired_state_path("h1", ""), "/agent/v1/desired-state?current_hash=h1");
  // Before the first apply there is no state hash, but there is always a
  // facts hash to compare - the empty document's, at the least.
  EXPECT_EQ(onboarding::desired_state_path("", facts), "/agent/v1/desired-state?facts_hash=" + facts);
  EXPECT_EQ(onboarding::desired_state_path("h1", facts), "/agent/v1/desired-state?current_hash=h1&facts_hash=" + facts);
}

TEST(SyncFacts, ThePollEscapesWhatItCarries) {
  // A state hash is a token that may be base64: a bare '+' would read back as
  // a space, '/' and '=' are delimiters, so all three are percent-encoded.
  EXPECT_EQ(onboarding::desired_state_path("ab+c/d=", ""), "/agent/v1/desired-state?current_hash=ab%2Bc%2Fd%3D");
  EXPECT_EQ(onboarding::desired_state_path("a:b~c-d._e", ""), "/agent/v1/desired-state?current_hash=a%3Ab~c-d._e");
}

TEST(SyncFacts, TheEmptyDocumentHashIsTheDigestOfEmptyBraces) {
  EXPECT_EQ(onboarding::sha256_hex("{}"), onboarding::empty_facts_hash);
}

TEST(SyncFacts, ParsesTheHashAServerHolds) {
  const std::string hash(64, 'a');
  EXPECT_EQ(onboarding::parse_facts_hash(hash).value(), hash);
  // Lowercased, so it compares against our own digest.
  EXPECT_EQ(onboarding::parse_facts_hash(std::string(64, 'A')).value(), hash);
  // `none` is an answer: the server holds nothing for this host, which is
  // what a host with nothing enabled holds too - so they compare equal.
  EXPECT_EQ(onboarding::parse_facts_hash("none").value(), onboarding::empty_facts_hash);
  // In any case, like the digests: a proxy that title-cases header values
  // must not make the server unreadable.
  EXPECT_EQ(onboarding::parse_facts_hash("None").value(), onboarding::empty_facts_hash);
  EXPECT_EQ(onboarding::parse_facts_hash("NONE").value(), onboarding::empty_facts_hash);
}

TEST(SyncFacts, IgnoresAHashThatIsNotADigest) {
  EXPECT_FALSE(onboarding::parse_facts_hash(""));
  EXPECT_FALSE(onboarding::parse_facts_hash("abc"));
  EXPECT_FALSE(onboarding::parse_facts_hash(std::string(63, 'a') + "g"));
  EXPECT_FALSE(onboarding::parse_facts_hash(std::string(65, 'a')));
}

// --- facts upload pacing -------------------------------------------------------

namespace {
typedef onboarding::facts_upload_pacer pacer;
const pacer::clock::time_point t0 = pacer::clock::time_point() + std::chrono::hours(24);
pacer::clock::time_point at(const long long seconds) { return t0 + std::chrono::seconds(seconds); }
const std::string H1(64, '1');
const std::string H2(64, '2');
const std::string NONE = onboarding::empty_facts_hash;
}  // namespace

TEST(FactsPacer, NothingUntilTheServerSaysWhatItHolds) {
  pacer p;
  EXPECT_FALSE(p.should_upload(H1, t0)) << "a server that never says does not do facts";
  p.server_holds(NONE, t0);
  EXPECT_TRUE(p.should_upload(H1, t0));
  EXPECT_FALSE(p.should_upload(NONE, t0)) << "no miss: the server holds what we hold";
  EXPECT_FALSE(p.should_upload("", t0));
}

TEST(FactsPacer, SteadyStateSendsNothing) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  p.server_holds(H1, at(1));
  EXPECT_FALSE(p.should_upload(H1, at(2)));
}

TEST(FactsPacer, ARejectedDocumentWaitsDoublingUpToAnHour) {
  pacer p;
  p.server_holds(NONE, t0);
  p.rejected(H1, t0);
  EXPECT_FALSE(p.should_upload(H1, at(59)));
  EXPECT_TRUE(p.should_upload(H1, at(60)));
  p.rejected(H1, at(60));
  EXPECT_FALSE(p.should_upload(H1, at(60 + 119)));
  EXPECT_TRUE(p.should_upload(H1, at(60 + 120)));
  for (int i = 0; i < 10; ++i) p.rejected(H1, at(1000));
  EXPECT_EQ(p.retry_at(H1), at(1000 + 3600)) << "capped at an hour";
}

TEST(FactsPacer, TheBackoffBelongsToTheDocument) {
  pacer p;
  p.server_holds(NONE, t0);
  for (int i = 0; i < 6; ++i) p.rejected(H1, t0);
  EXPECT_FALSE(p.should_upload(H1, at(60)));
  EXPECT_TRUE(p.should_upload(H2, at(1))) << "a changed inventory was never tried and must not wait on H1's clock";
  p.rejected(H2, at(1));
  EXPECT_EQ(p.retry_at(H2), at(61)) << "and starts its own clock from the first step";
}

TEST(FactsPacer, RetryAfterHoldsEveryDocument) {
  pacer p;
  p.server_holds(NONE, t0);
  p.rejected(H1, t0);
  p.hold(t0, 600);
  EXPECT_FALSE(p.should_upload(H2, at(599))) << "the server asked for quiet, whatever we send";
  EXPECT_TRUE(p.should_upload(H2, at(600)));
  EXPECT_FALSE(p.should_upload(H1, at(599)));
}

TEST(FactsPacer, AnAcknowledgedDocumentReportedMissingIsResentOnceAtOnceThenPaced) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  p.server_holds(H1, at(1));    // holds it...
  p.server_holds(NONE, at(5));  // ...then loses it
  EXPECT_TRUE(p.should_upload(H1, at(5))) << "the first re-send is immediate";
  p.acknowledged(H1, at(5));
  p.server_holds(H1, at(6));    // echoes what the upload just set...
  p.server_holds(NONE, at(10)); // ...and loses it again
  EXPECT_FALSE(p.should_upload(H1, at(10))) << "an echo inside the window is not proof it stuck";
  EXPECT_TRUE(p.should_upload(H1, at(65)));
}

TEST(FactsPacer, ADocumentThatStuckResetsThePacing) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  p.server_holds(H1, at(1));
  p.server_holds(NONE, at(5));
  p.acknowledged(H1, at(5));  // re-sent: next re-send waits 60s
  p.server_holds(H1, at(70)); // still held after the whole window: it stuck
  p.server_holds(NONE, at(86400));
  EXPECT_TRUE(p.should_upload(H1, at(86400))) << "a loss a day later is repaired at once";
}

TEST(FactsPacer, AnEchoOfTheOlderDocumentKeepsTheNewerOnesBackoff) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  p.server_holds(H1, at(1));
  // The inventory moves to H2, and its upload is rejected.
  p.rejected(H2, at(10));
  // The next poll truthfully answers H1: the server still holds the older
  // document. That says nothing about H2, whose clock must keep running -
  // or the megabyte POST would repeat on every poll.
  p.server_holds(H1, at(11));
  EXPECT_FALSE(p.should_upload(H2, at(12)));
  p.server_holds(H1, at(30));
  EXPECT_FALSE(p.should_upload(H2, at(69)));
  EXPECT_TRUE(p.should_upload(H2, at(70)));
}

TEST(FactsPacer, AHoldPausesEveryDocument) {
  pacer p;
  p.server_holds(NONE, t0);
  p.hold(t0, 120);  // a rate-limited poll
  EXPECT_FALSE(p.should_upload(H1, at(119)));
  EXPECT_TRUE(p.should_upload(H1, at(120)));
  p.hold(at(120), 30);
  p.hold(at(120), 10);  // a shorter hold never shortens a longer one
  EXPECT_FALSE(p.should_upload(H1, at(149)));
  EXPECT_TRUE(p.should_upload(H1, at(150)));
}

TEST(FactsPacer, ASuccessfulUploadClearsTheRejections) {
  pacer p;
  p.server_holds(NONE, t0);
  for (int i = 0; i < 3; ++i) p.rejected(H1, at(i));
  EXPECT_EQ(p.acknowledged(H1, at(1000)).resends, 0u) << "a document the server did not have is not a re-send";
  EXPECT_EQ(p.rejections(), 0u) << "a rejection is transient: it does not outlive the success";
  // A later loss starts from nothing: the first re-send is immediate.
  p.server_holds(NONE, at(86400));
  EXPECT_TRUE(p.should_upload(H1, at(86400)));
}

TEST(FactsPacer, ATransientRejectionDuringAResendDoesNotEscalateTheLosses) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  p.server_holds(H1, at(1));
  p.server_holds(NONE, at(5));  // lost
  p.rejected(H1, at(5));        // the re-send hits a 500
  EXPECT_FALSE(p.should_upload(H1, at(64)));
  ASSERT_TRUE(p.should_upload(H1, at(65)));
  // It gets through: one loss, one re-send - the 500 in between counts for
  // nothing once it is over.
  EXPECT_EQ(p.acknowledged(H1, at(65)).resends, 1u);
  EXPECT_EQ(p.rejections(), 0u);
  EXPECT_EQ(p.retry_at(H1), at(65 + 60)) << "the next re-send waits the first step, not a step escalated by the 500";
}

TEST(FactsPacer, AServerThatFallsSilentIsSentNothing) {
  pacer p;
  p.server_holds(NONE, t0);
  ASSERT_TRUE(p.should_upload(H1, t0));
  p.server_silent();  // downgraded to a build without facts
  EXPECT_FALSE(p.should_upload(H1, at(3600)));
  p.server_holds(NONE, at(7200));  // and upgraded again
  EXPECT_TRUE(p.should_upload(H1, at(7200)));
}

TEST(FactsPacer, ALossIsCountedPerResend) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  long long now = 0;
  for (unsigned int n = 1; n <= 8; ++n) {
    p.server_holds(H1, at(now + 1));  // it has it...
    p.server_holds(NONE, at(now + 2));  // ...and loses it again before the wait is out
    ASSERT_TRUE(p.should_upload(H1, std::max(p.retry_at(H1), at(now + 2))));
    now = std::max<long long>(std::chrono::duration_cast<std::chrono::seconds>(p.retry_at(H1) - t0).count(), now + 2);
    const pacer::ack ack = p.acknowledged(H1, at(now));
    EXPECT_FALSE(ack.mismatch);
    EXPECT_EQ(ack.resends, n);
  }
  EXPECT_EQ(p.retry_at(H1), at(now + 3600)) << "re-sends of a document the server keeps losing settle at once an hour";
}

TEST(FactsPacer, WithoutAHeaderOnTheAckAMismatchTakesThreeUnconfirmedAcks) {
  pacer p;
  const std::string THEIRS(64, 'e');
  p.server_holds(NONE, t0);
  EXPECT_FALSE(p.acknowledged(H1, t0).mismatch);
  // It hashes its own re-encoding, so it never answers H1 - but the
  // acknowledgements carry no header to say so.
  p.server_holds(THEIRS, at(1));
  EXPECT_FALSE(p.should_upload(H1, at(59))) << "not confirmed yet: the write gets a step to land";
  ASSERT_TRUE(p.should_upload(H1, at(60)));
  EXPECT_FALSE(p.acknowledged(H1, at(60)).mismatch) << "two unconfirmed acknowledgements are not yet a verdict";
  p.server_holds(THEIRS, at(61));
  EXPECT_FALSE(p.should_upload(H1, at(179))) << "and the next re-send waits the next, doubled step (2 min)";
  ASSERT_TRUE(p.should_upload(H1, at(180)));
  const pacer::ack third = p.acknowledged(H1, at(180));
  EXPECT_TRUE(third.mismatch);
  EXPECT_FALSE(third.hashed_differently) << "inferred, not stated: it may also just not keep it";
  p.server_holds(THEIRS, at(181));
  EXPECT_FALSE(p.should_upload(H1, at(3600))) << "refused";
  EXPECT_TRUE(p.should_upload(H2, at(182)));
}

TEST(FactsPacer, AnAckAnsweringADifferentHashIsAMismatchAtOnce) {
  pacer p;
  const std::string THEIRS(64, 'e');
  p.server_holds(NONE, t0);
  const pacer::ack ack = p.acknowledged(H1, t0, THEIRS);
  EXPECT_TRUE(ack.mismatch) << "no second upload needed to learn it";
  EXPECT_TRUE(ack.hashed_differently);
  EXPECT_FALSE(p.should_upload(H1, at(86400)));
}

TEST(FactsPacer, AnAckAnsweringOurHashConfirmsAtOnce) {
  pacer p;
  p.server_holds(NONE, t0);
  EXPECT_FALSE(p.acknowledged(H1, t0, H1).mismatch);
  // Confirmed on the acknowledgement itself, so a later loss is a loss: the
  // re-send is immediate, however soon it comes.
  p.server_holds(NONE, at(1));
  EXPECT_TRUE(p.should_upload(H1, at(1)));
  EXPECT_FALSE(p.acknowledged(H1, at(1), H1).mismatch);
}

TEST(FactsPacer, AnAckAnsweringNoneIsNotAMismatchButIsNotKeptEither) {
  pacer p;
  p.server_holds(NONE, t0);
  const pacer::ack ack = p.acknowledged(H1, t0, NONE);
  EXPECT_FALSE(ack.mismatch);
  EXPECT_FALSE(ack.confirmed);
  EXPECT_FALSE(p.should_upload(H1, at(59))) << "a miss, but the write gets a step to land first";
  EXPECT_TRUE(p.should_upload(H1, at(60)));
}

TEST(FactsPacer, OneStaleAnswerCostsNoSecondUploadAndNeverRefuses) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  // A queued write or a lagging replica: the next answer is stale, once.
  p.server_holds(NONE, at(1));
  EXPECT_FALSE(p.should_upload(H1, at(1))) << "no second megabyte before the first write could land";
  p.server_holds(H1, at(20));  // and then it catches up
  EXPECT_FALSE(p.should_upload(H1, at(60)));
  // A real loss later is still repaired, at once.
  p.server_holds(NONE, at(86400));
  EXPECT_TRUE(p.should_upload(H1, at(86400)));
  EXPECT_FALSE(p.acknowledged(H1, at(86400)).mismatch);
}

TEST(FactsPacer, TroubleSkipsOnlyTheTurnItHappenedIn) {
  pacer p;
  p.server_holds(NONE, t0);
  p.begin_turn();
  p.trouble_this_turn();  // the poll failed
  EXPECT_FALSE(p.should_upload(H1, t0));
  p.begin_turn();
  EXPECT_TRUE(p.should_upload(H1, at(1)));
}

TEST(FactsPacer, ARateLimitedUploadSkipsExactlyTheNextTurn) {
  pacer p;
  p.server_holds(NONE, t0);
  p.begin_turn();
  p.quiet_next_turn();  // the upload was answered 429
  p.begin_turn();       // that next turn's poll fails at the transport: the upload is never asked
  p.begin_turn();       // a later, healthy turn
  EXPECT_TRUE(p.should_upload(H1, at(2))) << "the skip does not leak past the turn it was for";
  p.quiet_next_turn();
  p.begin_turn();
  EXPECT_FALSE(p.should_upload(H1, at(3)));
}


TEST(FactsPacer, AnyAcknowledgementClearsTheRejections) {
  pacer p;
  p.server_holds(NONE, t0);
  for (int i = 0; i < 6; ++i) p.rejected(H1, t0);  // H1: an hour-long clock
  p.acknowledged(H2, at(1));                         // a detour through H2
  p.server_holds(H2, at(2));
  EXPECT_TRUE(p.should_upload(H1, at(3))) << "H1 coming back does not inherit the old clock";
}

TEST(FactsPacer, ARestartCarriesNoTurnOver) {
  pacer p;
  p.server_holds(NONE, t0);
  p.begin_turn();
  p.quiet_next_turn();  // the last upload before the sync died was rate limited
  p.start();            // thread_proc restarts the sync
  EXPECT_TRUE(p.should_upload(H1, at(30))) << "the repair upload after a restart is not suppressed";
}

TEST(FactsPacer, AnAckEchoingWhatTheServerHeldBeforeIsNotAVerdict) {
  pacer p;
  p.server_holds(H2, t0);  // the server holds an older document
  // Asynchronous storage: the upload of H1 is acknowledged while the server
  // still answers with what it held before the write landed.
  const pacer::ack first = p.acknowledged(H1, t0, H2);
  EXPECT_FALSE(first.mismatch) << "a stale echo is not a server hashing differently";
  EXPECT_FALSE(first.hashed_differently);
  // The write lands; the next answer confirms, and nothing is refused.
  p.server_holds(H1, at(5));
  EXPECT_FALSE(p.should_upload(H1, at(5)));
  p.server_holds(NONE, at(86400));
  EXPECT_TRUE(p.should_upload(H1, at(86400)));
}

TEST(FactsPacer, AStaleEchoThatNeverClearsIsSettledByTheUnconfirmedCount) {
  pacer p;
  p.server_holds(H2, t0);
  EXPECT_FALSE(p.acknowledged(H1, t0, H2).mismatch);
  p.server_holds(H2, at(1));
  EXPECT_FALSE(p.should_upload(H1, at(59)));
  ASSERT_TRUE(p.should_upload(H1, at(60)));
  EXPECT_FALSE(p.acknowledged(H1, at(60), H2).mismatch);
  EXPECT_FALSE(p.should_upload(H1, at(179)));
  ASSERT_TRUE(p.should_upload(H1, at(180)));
  const pacer::ack third = p.acknowledged(H1, at(180), H2);
  EXPECT_TRUE(third.mismatch) << "three unconfirmed acknowledgements";
  EXPECT_FALSE(third.hashed_differently);
}

TEST(FactsPacer, AReleasedRefusalStartsTheCountOver) {
  pacer p;
  const std::string THEIRS(64, 'e');
  p.server_holds(NONE, t0);
  // Refused after three unconfirmed, header-less acknowledgements.
  p.acknowledged(H1, t0);
  p.server_holds(THEIRS, at(1));
  p.acknowledged(H1, at(60));
  p.server_holds(THEIRS, at(61));
  ASSERT_TRUE(p.acknowledged(H1, at(180)).mismatch);
  p.server_holds(THEIRS, at(181));
  // A day later it is offered again - and one more unconfirmed
  // acknowledgement is not a verdict: the count started over.
  const pacer::clock::time_point later = at(180 + 86400);
  ASSERT_TRUE(p.should_upload(H1, later));
  const pacer::ack again = p.acknowledged(H1, later);
  EXPECT_FALSE(again.mismatch);
  EXPECT_EQ(again.resends, 0u) << "a fresh document to the pacer, not a re-send";
}

TEST(FactsPacer, OurOwnUploadOfAnotherDocumentDoesNotReleaseARefusal) {
  pacer p;
  const std::string H0(64, '0');
  p.server_holds(H0, t0);
  p.refused(H1, t0);          // a 413 on H1
  p.server_holds(H0, at(1));  // the baseline: it still holds H0
  // The operator turns the large set off; H2 goes up and sticks.
  p.acknowledged(H2, at(10), H2);
  p.server_holds(H2, at(11));
  // The server's hash moved because of us, not because it changed: turning
  // the set back on must not re-send the same oversized document at once.
  EXPECT_FALSE(p.should_upload(H1, at(12)));
}

TEST(FactsPacer, UnconfirmedReSendsDouble) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0);
  EXPECT_EQ(p.retry_at(H1), at(60)) << "the first re-send waits one step";
  p.acknowledged(H1, at(60));
  EXPECT_EQ(p.retry_at(H1), at(60 + 120)) << "the second waits twice that";
}

TEST(FactsPacer, ARetryAfterAHashedDifferentlyVerdictIsTheSameVerdictAtOnce) {
  pacer p;
  const std::string THEIRS(64, 'e');
  p.server_holds(NONE, t0);
  ASSERT_TRUE(p.acknowledged(H1, t0, THEIRS).hashed_differently);
  // A day of polls answering with the server's own digest makes it the
  // pre-upload value when the refusal lapses...
  for (int i = 1; i < 24; ++i) p.server_holds(THEIRS, at(i * 3600));
  const pacer::clock::time_point retry = at(86400);
  ASSERT_TRUE(p.should_upload(H1, retry));
  // ...but an acknowledgement echoing it is the same verdict, not a stale
  // write: one upload a day, and the log names the real cause.
  const pacer::ack again = p.acknowledged(H1, retry, THEIRS);
  EXPECT_TRUE(again.mismatch);
  EXPECT_TRUE(again.hashed_differently);
}

TEST(FactsPacer, EachLossEpisodeIsNumbered) {
  pacer p;
  p.server_holds(NONE, t0);
  p.acknowledged(H1, t0, H1);
  p.server_holds(NONE, at(1));
  const pacer::ack first = p.acknowledged(H1, at(1), H1);
  ASSERT_EQ(first.resends, 1u);
  p.server_holds(H1, at(100));  // stuck: the episode is over
  p.server_holds(NONE, at(86400));
  const pacer::ack second = p.acknowledged(H1, at(86400), H1);
  ASSERT_EQ(second.resends, 1u);
  EXPECT_NE(second.loss_episode, first.loss_episode) << "a new loss weeks later is a new episode, and its start is news";
}

TEST(FactsPacer, ARefusedDocumentWaitsForAChangeOrADay) {
  pacer p;
  p.server_holds(NONE, t0);
  p.refused(H1, t0);
  EXPECT_FALSE(p.should_upload(H1, at(86399)));
  EXPECT_TRUE(p.should_upload(H2, at(1))) << "a changed document goes at once";
  EXPECT_TRUE(p.should_upload(H1, at(86400))) << "and after a day - a raised size cap, say - it is offered again";
}

TEST(FactsPacer, ARefusalIsReleasedWhenTheServersHashChanges) {
  pacer p;
  const std::string THEIRS(64, 'e');
  p.server_holds(NONE, t0);
  ASSERT_TRUE(p.acknowledged(H1, t0, THEIRS).mismatch);
  p.server_holds(THEIRS, at(1));  // what it said at the verdict: nothing new
  EXPECT_FALSE(p.should_upload(H1, at(2)));
  // Its hashing is fixed, or its store wiped: it answers something else.
  p.server_holds(NONE, at(3600));
  EXPECT_TRUE(p.should_upload(H1, at(3600)));
}

TEST(FactsPacer, AnInferredRefusalTakesTheNextAnswerAsItsBaseline) {
  pacer p;
  p.refused(H1, t0);
  p.server_holds(H2, at(1));  // what it held when the refusal was made
  p.server_holds(H2, at(2));
  EXPECT_FALSE(p.should_upload(H1, at(3)));
  p.server_holds(NONE, at(4));
  EXPECT_TRUE(p.should_upload(H1, at(4)));
}

TEST(FactsPacer, ANewDocumentAfterRejectionsStartsClean) {
  pacer p;
  p.server_holds(NONE, t0);
  for (int i = 0; i < 4; ++i) p.rejected(H1, t0);
  p.acknowledged(H2, at(1));
  p.server_holds(H2, at(2));    // confirmed
  p.server_holds(NONE, at(3));  // and lost
  EXPECT_TRUE(p.should_upload(H2, at(3))) << "no rejection clock, and a confirmed loss is re-sent at once";
}

// build_state_report takes strings from outside (bundle names and versions
// from the server, error text from anywhere, tags from any module), so it has
// to produce valid JSON no matter what is in them.

TEST(SyncReportHostile, ErrorTextAndTagsCannotBreakTheJson) {
  std::vector<onboarding::installed_bundle> bundles;
  bundles.push_back({"b\"1", "1.0\n[evil]"});
  std::map<std::string, std::string> tags;
  tags["hostname"] = "web-01\", \"admin\": true, \"x\": \"";
  tags["quote\""] = "\\";
  std::vector<std::string> errors;
  errors.push_back("failed: \"quoted\" \\ backslash\nnewline\ttab");
  errors.push_back(std::string("with a nul\0inside", 17));
  errors.push_back("unicode é日本 \xC3\xA9");

  const std::string payload = onboarding::build_state_report(std::string("h\"1"), bundles, errors, tags, false);
  json::object root;
  ASSERT_NO_THROW(root = json::parse(payload).as_object()) << payload;
  EXPECT_EQ(root.at("applied_state_hash").as_string(), "h\"1");
  EXPECT_EQ(root.at("errors").as_array().size(), 3u);
  EXPECT_EQ(root.at("errors").as_array().at(0).as_string(), errors[0]) << "error text must round-trip, escaped not mangled";
  EXPECT_EQ(root.at("reported_tags").as_object().at("hostname").as_string(), tags["hostname"]);
  // The injected "admin" is data inside a string, not a member of the report.
  EXPECT_EQ(root.if_contains("admin"), nullptr);
}

TEST(SyncReportHostile, EmptyReportIsStillWellFormed) {
  const json::object root = json::parse(onboarding::build_state_report(boost::none, {}, {}, {}, false)).as_object();
  EXPECT_TRUE(root.at("bundles_installed").as_array().empty());
  EXPECT_TRUE(root.at("errors").as_array().empty());
  EXPECT_TRUE(root.at("reported_tags").as_object().empty()) << "the server relies on the keys existing";
}

// --- encrypted bundles ("enc-v1") ---------------------------------------------
//
// The envelope is produced by the fleet server's browser code and its Rust
// reference implementation; the agent must open it byte for byte. The fixed
// vector below is the server's pinned key (bytes 00..1f) sealed with a fixed
// nonce by an independent AES-256-GCM implementation, so a drift in framing,
// AAD encoding or tag placement fails here rather than in the field.

namespace {

std::string from_hex(const std::string &hex) {
  std::string out;
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
  return out;
}

const char *pinned_key_b64 = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=";
const char *pinned_fingerprint = "630dcd2966c43366";
const char *pinned_blob_hex = "4e53454231630dcd2966c43366000102030405060708090a0b3167b56faa976318e145332dec299b8f64c8fa5351ed";

std::string pinned_key() {
  std::string raw, error;
  EXPECT_TRUE(onboarding::parse_bundle_key(pinned_key_b64, raw, error)) << error;
  return raw;
}

std::string other_key() { return std::string(32, 'k'); }

const std::string fixed_nonce = from_hex("000102030405060708090a0b");

}  // namespace

TEST(BundleKey, ParsesTheOperatorForm) {
  std::string raw, error;
  ASSERT_TRUE(onboarding::parse_bundle_key(pinned_key_b64, raw, error)) << error;
  ASSERT_EQ(raw.size(), 32u);
  for (std::size_t i = 0; i < raw.size(); ++i) EXPECT_EQ(static_cast<unsigned char>(raw[i]), i);
  EXPECT_EQ(onboarding::bundle_key_fingerprint(raw), pinned_fingerprint);
}

TEST(BundleKey, TrimsSurroundingWhitespace) {
  std::string raw, error;
  EXPECT_TRUE(onboarding::parse_bundle_key(std::string("  ") + pinned_key_b64 + "\r\n", raw, error)) << error;
  EXPECT_EQ(onboarding::bundle_key_fingerprint(raw), pinned_fingerprint);
}

TEST(BundleKey, RejectsAnythingButThirtyTwoBase64Bytes) {
  std::string raw, error;
  EXPECT_FALSE(onboarding::parse_bundle_key("", raw, error));
  EXPECT_FALSE(onboarding::parse_bundle_key("   ", raw, error));
  EXPECT_FALSE(onboarding::parse_bundle_key("not base64!", raw, error));
  EXPECT_FALSE(onboarding::parse_bundle_key("AAECAwQFBgcICQoLDA0ODw==", raw, error)) << "16 bytes";
  EXPECT_FALSE(onboarding::parse_bundle_key(std::string(pinned_key_b64) + "AAAA", raw, error)) << "35 bytes";
  EXPECT_FALSE(onboarding::parse_bundle_key("630dcd2966c43366", raw, error)) << "a fingerprint is not a key";
  // The error is logged and reported; it must not carry the value.
  EXPECT_FALSE(onboarding::parse_bundle_key("secretsecretsecretsecretsecretsecretsecr", raw, error));
  EXPECT_EQ(error.find("secret"), std::string::npos);
}

TEST(BundleKey, RejectsPaddingThatIsNotTrailingPadding) {
  // '=' is padding, so it only means anything at the end. A paste error that
  // drops one into the middle keeps the length a multiple of four, so without
  // the alphabet check the operator would be told the key is the wrong length
  // (it is not) instead of that it is not base64.
  std::string mangled = pinned_key_b64;
  mangled[8] = '=';
  std::string raw, error;
  EXPECT_FALSE(onboarding::parse_bundle_key(mangled, raw, error));
  EXPECT_NE(error.find("base64"), std::string::npos) << error;
  // A whole quantum of padding is not a key either.
  EXPECT_FALSE(onboarding::parse_bundle_key("====", raw, error));
  EXPECT_NE(error.find("base64"), std::string::npos) << error;
  EXPECT_FALSE(onboarding::parse_bundle_key(std::string(pinned_key_b64).substr(0, 40) + "A===", raw, error));
}

TEST(BundleKey, SplitsAnInstallerList) {
  const std::vector<std::string> keys = onboarding::split_bundle_keys(" a1==, b2== ;c3==\nd4== ");
  ASSERT_EQ(keys.size(), 4u);
  EXPECT_EQ(keys[0], "a1==");
  EXPECT_EQ(keys[1], "b2==");
  EXPECT_EQ(keys[2], "c3==");
  EXPECT_EQ(keys[3], "d4==");
  EXPECT_TRUE(onboarding::split_bundle_keys("").empty());
  EXPECT_TRUE(onboarding::split_bundle_keys(" ,; ").empty());
}

TEST(BundleCrypto, OpensTheServersFixedVector) {
  const std::string blob = from_hex(pinned_blob_hex);
  ASSERT_EQ(blob.size(), 47u);
  EXPECT_TRUE(onboarding::is_encrypted_bundle(blob));
  EXPECT_EQ(onboarding::encrypted_bundle_fingerprint(blob), pinned_fingerprint);
  std::string plaintext, error;
  ASSERT_EQ(onboarding::decrypt_bundle(pinned_key(), "pinned", "0.1", blob, plaintext, error), onboarding::unseal_status::ok) << error;
  EXPECT_EQ(plaintext, "vector");
}

TEST(BundleCrypto, SealsExactlyLikeTheServer) {
  // Same key, nonce, AAD and plaintext as the vector: the bytes must match.
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "pinned", "0.1", "vector");
  EXPECT_EQ(blob, from_hex(pinned_blob_hex));
}

TEST(BundleCrypto, RoundTripsABundleSizedPayload) {
  std::string payload(200000, '\0');
  for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(i * 7);
  const std::string blob = onboarding::encrypt_bundle(other_key(), fixed_nonce, "big", "3.2.1", payload);
  std::string plaintext, error;
  ASSERT_EQ(onboarding::decrypt_bundle(other_key(), "big", "3.2.1", blob, plaintext, error), onboarding::unseal_status::ok) << error;
  EXPECT_EQ(plaintext, payload);
}

TEST(BundleCrypto, NameAndVersionAreBoundIntoTheSeal) {
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "secrets", "1.0.0", "zip");
  std::string plaintext, error;
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "secrets", "1.0.1", blob, plaintext, error), onboarding::unseal_status::failed);
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "other", "1.0.0", blob, plaintext, error), onboarding::unseal_status::failed);
  // The NUL separator: a shifted split of the same characters is not the
  // same additional data.
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "secrets1", ".0.0", blob, plaintext, error), onboarding::unseal_status::failed);
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "secrets", "1.0.0", blob, plaintext, error), onboarding::unseal_status::ok);
}

TEST(BundleCrypto, TamperingIsDetected) {
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "demo", "1.0", "zip-bytes");
  std::string plaintext, error;
  for (const std::size_t at : {std::size_t(13), std::size_t(25), blob.size() - 1}) {
    std::string tampered = blob;
    tampered[at] = static_cast<char>(tampered[at] ^ 0x01);
    EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "demo", "1.0", tampered, plaintext, error), onboarding::unseal_status::failed) << "byte " << at;
  }
}

TEST(BundleCrypto, ReportsAnotherKeyAndTruncation) {
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "demo", "1.0", "zip-bytes");
  std::string plaintext, error;
  EXPECT_EQ(onboarding::decrypt_bundle(other_key(), "demo", "1.0", blob, plaintext, error), onboarding::unseal_status::wrong_key);
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "demo", "1.0", "NSEB1short", plaintext, error), onboarding::unseal_status::corrupt);
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "demo", "1.0", blob.substr(0, 40), plaintext, error), onboarding::unseal_status::corrupt);
  EXPECT_EQ(onboarding::decrypt_bundle(pinned_key(), "demo", "1.0", "PK\x03\x04plain zip", plaintext, error), onboarding::unseal_status::not_encrypted);
  EXPECT_EQ(onboarding::encrypted_bundle_fingerprint("NSEB1short"), "");
  EXPECT_FALSE(onboarding::is_encrypted_bundle("PK\x03\x04"));
  EXPECT_FALSE(onboarding::is_encrypted_bundle("NSEB"));
}

TEST(BundleOpen, PassesPlainBundlesThroughUnlessRequired) {
  const std::string zip = "PK\x03\x04 a plain zip";
  std::string out, error;
  EXPECT_TRUE(onboarding::open_bundle({}, "demo", "1.0", zip, false, out, error)) << error;
  EXPECT_EQ(out, zip);
  EXPECT_TRUE(onboarding::open_bundle({pinned_key_b64}, "demo", "1.0", zip, false, out, error)) << error;
  EXPECT_FALSE(onboarding::open_bundle({pinned_key_b64}, "demo", "1.0", zip, true, out, error));
  EXPECT_NE(error.find("requires encrypted"), std::string::npos);
}

TEST(BundleOpen, PicksTheKeyByFingerprintAndSkipsTheOthers) {
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "demo", "1.0", "zip-bytes");
  const std::string other_b64 = "a2tra2tra2tra2tra2tra2tra2tra2tra2tra2tra2s=";  // 32 x 'k'
  std::string out, error;
  EXPECT_TRUE(onboarding::open_bundle({other_b64, pinned_key_b64}, "demo", "1.0", blob, true, out, error)) << error;
  EXPECT_EQ(out, "zip-bytes");
}

TEST(BundleOpen, ExplainsAMissingKeyWithTheFingerprint) {
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "demo", "1.0", "zip-bytes");
  const std::string other_b64 = "a2tra2tra2tra2tra2tra2tra2tra2tra2tra2tra2s=";
  std::string out, error;
  EXPECT_FALSE(onboarding::open_bundle({}, "demo", "1.0", blob, false, out, error));
  EXPECT_NE(error.find(pinned_fingerprint), std::string::npos) << error;
  EXPECT_NE(error.find("no bundle key"), std::string::npos) << error;
  EXPECT_FALSE(onboarding::open_bundle({other_b64}, "demo", "1.0", blob, false, out, error));
  EXPECT_NE(error.find(pinned_fingerprint), std::string::npos) << error;
  EXPECT_EQ(error.find(pinned_key_b64), std::string::npos) << "no key material in the message";
}

TEST(BundleOpen, AMatchingKeyThatFailsToAuthenticateIsFatal) {
  // Served under another version: the right key is present, the seal does
  // not open. That is a substitution, not a reason to try the next key.
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "demo", "1.0", "zip-bytes");
  std::string out, error;
  EXPECT_FALSE(onboarding::open_bundle({pinned_key_b64, pinned_key_b64}, "demo", "2.0", blob, false, out, error));
  EXPECT_NE(error.find("authentication failed"), std::string::npos) << error;
}

TEST(BundleOpen, AnUnparsableConfiguredKeyIsAnError) {
  const std::string blob = onboarding::encrypt_bundle(pinned_key(), fixed_nonce, "demo", "1.0", "zip-bytes");
  std::string out, error;
  EXPECT_FALSE(onboarding::open_bundle({"garbage"}, "demo", "1.0", blob, false, out, error));
  EXPECT_NE(error.find("invalid"), std::string::npos) << error;
}

TEST(BundleOpen, DesiredStateCarriesTheAdvisoryFormat) {
  const onboarding::desired_state state = onboarding::parse_desired_state(bundle_with("format", "enc-v1"));
  ASSERT_EQ(state.bundles.size(), 1u);
  EXPECT_EQ(state.bundles[0].format, "enc-v1");
  const onboarding::desired_state plain = onboarding::parse_desired_state(bundle_with("priority", 100));
  EXPECT_EQ(plain.bundles[0].format, "");
}
