// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for libs/settings_manager/settings_manager_impl.{h,cpp}.
//
// Focus:
//  - expand_context: pure mapping of short protocol names to default URLs.
//  - boot(): parsing of boot.ini sections, in particular the [paths] section
//    added by Phase 1.5 of the shared-folder migration. We build a tiny
//    boot.ini in a temp dir, point a mock provider_interface at it, and
//    assert the right callbacks fire with the right values.

#include "settings_manager_impl.h"

#include <config.h>
#include <gtest/gtest.h>

#include <settings/client/settings_proxy.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <boost/asio/ip/host_name.hpp>
#include <boost/filesystem.hpp>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <settings/test_helpers.hpp>
#include <str/utils.hpp>
#include <string>
#include <thread>
#include <vector>

namespace {

// Mock provider that
//  - hands back a caller-controlled path for any expand_path call (the test
//    arranges this to be a temp boot.ini), and
//  - records every apply_path_overrides invocation so tests can assert on it.
class recording_provider : public settings_manager::provider_interface {
 public:
  explicit recording_provider(std::string boot_ini_path) : boot_ini_path_(std::move(boot_ini_path)), logger_(settings_test::make_null_logger()) {}

  std::string expand_path(std::string) override { return boot_ini_path_; }
  nsclient::logging::logger_instance get_logger() const override { return logger_; }
  void apply_path_overrides(std::map<std::string, std::string> overrides) override {
    overrides_ = std::move(overrides);
    apply_count_++;
    calls_.push_back("paths");
  }
  void apply_layout(const std::string &mode) override {
    layout_mode_ = mode;
    layout_count_++;
    calls_.push_back("layout");
  }
  void validate_path_overrides() override { calls_.push_back("validate"); }
  void prepare_shared_folder() override { calls_.push_back("shared-folder"); }
  void prepare_trust_store() override { calls_.push_back("trust-store"); }

  const std::map<std::string, std::string> &overrides() const { return overrides_; }
  int apply_count() const { return apply_count_; }
  const std::string &layout_mode() const { return layout_mode_; }
  int layout_count() const { return layout_count_; }
  // The order the hooks fired in, which is load-bearing: see the ordering tests.
  const std::vector<std::string> &calls() const { return calls_; }

 private:
  std::string boot_ini_path_;
  nsclient::logging::logger_instance logger_;
  std::map<std::string, std::string> overrides_;
  int apply_count_ = 0;
  std::string layout_mode_;
  int layout_count_ = 0;
  std::vector<std::string> calls_;
};

// Most boot() tests want a single boot.ini under a unique temp dir plus a
// matching provider. The fixture also wraps each test in destroy_settings to
// keep the static settings_impl pointer clean across tests.
class SettingsManagerBootTest : public ::testing::Test {
 protected:
  settings_test::temp_dir dir_;
  boost::filesystem::path boot_ini_;
  std::unique_ptr<recording_provider> provider_;

  void SetUp() override {
    boot_ini_ = dir_.file("boot.ini");
    provider_ = std::make_unique<recording_provider>(boot_ini_.string());
  }

  void TearDown() override { settings_manager::destroy_settings(); }

  // Write a boot.ini with the given body. Tests append a `[settings] 1=dummy`
  // pointer so boot() can complete via the no-op dummy backend without
  // touching any real configuration files on disk.
  void write_boot_ini(const std::string &body) { settings_test::write_file(boot_ini_, body + "\n[settings]\n1=dummy\n"); }
};

// ---------------------------------------------------------------------------
// expand_context
// ---------------------------------------------------------------------------

TEST(SettingsManagerExpandContext, IniMapsToDefaultIniLocation) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  EXPECT_EQ(impl.expand_context("ini"), DEFAULT_CONF_INI_LOCATION);
}

TEST(SettingsManagerExpandContext, DummyMapsToDummyUrl) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  EXPECT_EQ(impl.expand_context("dummy"), "dummy://");
}

TEST(SettingsManagerExpandContext, UnknownKeyPassesThrough) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  // Anything not recognised - including fully-formed URLs - should round-trip.
  EXPECT_EQ(impl.expand_context("ini://D:/somewhere.ini"), "ini://D:/somewhere.ini");
  EXPECT_EQ(impl.expand_context(""), "");
}

// --- issue #458: host name placeholders in a settings context ---------------

TEST(SettingsManagerExpandContext, ExpandsHostNamePlaceholders) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  // What [/includes] hands to create_instance, so one shared configuration can
  // pull in a per-host file.
  const std::string host = str::utils::getToken(boost::asio::ip::host_name(), '.').first;
  EXPECT_EQ(impl.expand_context("${host}-nsclient.ini"), host + "-nsclient.ini");
  EXPECT_EQ(impl.expand_context("${hostname}.ini"), boost::asio::ip::host_name() + ".ini");
  EXPECT_EQ(impl.expand_context("ini://${shared-path}/${host}.ini"), "ini://${shared-path}/" + host + ".ini");
}

TEST(SettingsManagerExpandContext, LeavesPathTokensToThePathManager) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  // The two kinds of placeholder share a syntax; this pass must not consume
  // a token that expand_path is going to resolve later.
  EXPECT_EQ(impl.expand_context("ini://${shared-path}/nsclient.ini"), "ini://${shared-path}/nsclient.ini");
}

TEST(SettingsManagerExpandContext, DoesNotResolveTheAutoShorthand) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  // A context named "auto" is a name. Only the submit clients' host name specs
  // give "auto" its other meaning, which is why this does not go through
  // expand_hostname.
  EXPECT_EQ(impl.expand_context("auto"), "auto");
}

#ifdef WIN32
TEST(SettingsManagerExpandContext, WindowsAliases) {
  settings_test::temp_dir dir;
  const auto boot_ini = dir.file("boot.ini");
  recording_provider p(boot_ini.string());
  settings_manager::NSCSettingsImpl impl(&p);

  EXPECT_EQ(impl.expand_context("old"), DEFAULT_CONF_OLD_LOCATION);
  EXPECT_EQ(impl.expand_context("registry"), DEFAULT_CONF_REG_LOCATION);
  EXPECT_EQ(impl.expand_context("reg"), DEFAULT_CONF_REG_LOCATION);
}
#endif

// ---------------------------------------------------------------------------
// boot() - [paths] section (Phase 1.5)
// ---------------------------------------------------------------------------

TEST_F(SettingsManagerBootTest, MissingBootIniDoesNotApplyOverrides) {
  // No file written. boot() should complete without calling apply_path_overrides.
  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("dummy");

  EXPECT_EQ(provider_->apply_count(), 0);
  EXPECT_TRUE(provider_->overrides().empty());
}

TEST_F(SettingsManagerBootTest, EmptyPathsSectionDoesNotApplyOverrides) {
  // boot.ini exists but has no [paths] entries. Empty maps are a waste of an
  // apply call - the implementation must skip the push.
  write_boot_ini("");
  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->apply_count(), 0);
}

TEST_F(SettingsManagerBootTest, PathsSectionAppliesAllEntries) {
  write_boot_ini(
      "[paths]\n"
      "shared-path=D:\\custom\\nscp\n"
      "log-path=E:\\logs\\nscp\n"
      "certificate-path=D:\\custom\\nscp\\security\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->apply_count(), 1);
  const auto &ov = provider_->overrides();
  EXPECT_EQ(ov.size(), 3u);
  EXPECT_EQ(ov.at("shared-path"), "D:\\custom\\nscp");
  EXPECT_EQ(ov.at("log-path"), "E:\\logs\\nscp");
  EXPECT_EQ(ov.at("certificate-path"), "D:\\custom\\nscp\\security");
}

TEST_F(SettingsManagerBootTest, PathsSectionSkipsEmptyValues) {
  // An empty value in [paths] is treated as "not overridden" - it must not
  // appear in the map handed to the provider, otherwise downstream lookups
  // would return an empty string instead of falling back to the default.
  write_boot_ini(
      "[paths]\n"
      "shared-path=D:\\nscp\n"
      "log-path=\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->apply_count(), 1);
  const auto &ov = provider_->overrides();
  EXPECT_EQ(ov.size(), 1u);
  EXPECT_EQ(ov.count("log-path"), 0u);
  EXPECT_EQ(ov.at("shared-path"), "D:\\nscp");
}

TEST_F(SettingsManagerBootTest, PathsSectionAcceptsTemplatedValues) {
  // boot.ini values may contain ${var} references - they are passed through
  // verbatim and expanded later by the path resolver. The parser itself does
  // not interpret them.
  write_boot_ini(
      "[paths]\n"
      "certificate-path=${shared-path}/security\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->overrides().at("certificate-path"), "${shared-path}/security");
}

// ---------------------------------------------------------------------------
// boot() - [tls] section
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// [layout] - which on-disk layout this installation uses
// ---------------------------------------------------------------------------

TEST_F(SettingsManagerBootTest, LayoutModeIsHandedToTheProvider) {
  write_boot_ini("[layout]\nmode=modern\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->layout_count(), 1);
  EXPECT_EQ(provider_->layout_mode(), "modern");
}

TEST_F(SettingsManagerBootTest, MissingLayoutSectionAsksForNoParticularLayout) {
  // Every installation that predates the setting. An empty mode means "keep
  // whatever this host already uses" - boot() must not invent "legacy" and
  // hand that down as though the operator had asked for it.
  write_boot_ini("[paths]\nshared-path=/tmp/x\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->layout_count(), 1) << "the hook still fires, with an empty mode";
  EXPECT_EQ(provider_->layout_mode(), "");
}

TEST_F(SettingsManagerBootTest, UnknownLayoutModeIsPassedThroughVerbatim) {
  // boot() warns but does not rewrite: deciding what an unrecognised mode means
  // belongs to one place (nscp::paths::parse_layout), not two.
  write_boot_ini("[layout]\nmode=moderne\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->layout_mode(), "moderne");
}

TEST_F(SettingsManagerBootTest, EmptyLayoutModeIsTreatedAsAbsent) {
  write_boot_ini("[layout]\nmode=\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->layout_mode(), "");
}

TEST_F(SettingsManagerBootTest, LayoutIsAppliedBeforePathOverrides) {
  // The layout decides what ${shared-path} defaults to; an explicit [paths]
  // entry overrides that default. Applying them the other way round would let
  // the layout land on top of the operator's explicit choice.
  write_boot_ini("[layout]\nmode=modern\n[paths]\nshared-path=/tmp/explicit\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  const auto &calls = provider_->calls();
  const auto layout = std::find(calls.begin(), calls.end(), "layout");
  const auto paths = std::find(calls.begin(), calls.end(), "paths");
  ASSERT_NE(layout, calls.end());
  ASSERT_NE(paths, calls.end());
  EXPECT_LT(layout - calls.begin(), paths - calls.begin()) << "layout must be applied before the path overrides";
}

TEST_F(SettingsManagerBootTest, SharedFolderIsPreparedAfterPathOverridesAndBeforeTheStoreOpens) {
  // The folder has to be created and locked down before anything writes into
  // it, and against the operator's *final* paths - so after [paths], and before
  // the settings store is opened (the trust store export writes there).
  write_boot_ini("[layout]\nmode=modern\n[paths]\nshared-path=/tmp/explicit\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  const auto &calls = provider_->calls();
  const auto paths = std::find(calls.begin(), calls.end(), "paths");
  const auto shared = std::find(calls.begin(), calls.end(), "shared-folder");
  ASSERT_NE(paths, calls.end());
  ASSERT_NE(shared, calls.end());
  EXPECT_LT(paths - calls.begin(), shared - calls.begin()) << "the shared folder must be prepared against the final paths";
}

TEST_F(SettingsManagerBootTest, OverridesAreValidatedBeforeAnythingActsOnAPath) {
  // The CLI override layer is installed before boot() and cannot be judged
  // until the layout and [paths] are known. That deferral must not outlast
  // boot(): validation used to run only after boot() returned, which left a
  // bad --path-override in force across prepare_shared_folder() and
  // prepare_trust_store(). A --path-override ca-path=relative/ca.pem was then
  // used to write the trust store, dropped, and every later ${ca-path}
  // expansion named the compiled default - so the agent wrote its trust
  // material in one place and read it from another.
  write_boot_ini("[layout]\nmode=modern\n[paths]\nshared-path=/tmp/explicit\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  const auto &calls = provider_->calls();
  const auto paths = std::find(calls.begin(), calls.end(), "paths");
  const auto validate = std::find(calls.begin(), calls.end(), "validate");
  const auto shared = std::find(calls.begin(), calls.end(), "shared-folder");
  const auto trust = std::find(calls.begin(), calls.end(), "trust-store");
  ASSERT_NE(validate, calls.end()) << "the deferred overrides are never judged inside boot()";
  ASSERT_NE(paths, calls.end());
  ASSERT_NE(shared, calls.end());
  ASSERT_NE(trust, calls.end());
  // After [paths], because until then an override built from an operator's own
  // token cannot be told from a typo.
  EXPECT_LT(paths - calls.begin(), validate - calls.begin()) << "overrides judged before [paths] is applied";
  // ...and before anything acts on a path.
  EXPECT_LT(validate - calls.begin(), shared - calls.begin()) << "the shared folder is created against an unvalidated override";
  EXPECT_LT(validate - calls.begin(), trust - calls.begin()) << "the trust store is written against an unvalidated override";
}

TEST_F(SettingsManagerBootTest, OverridesAreValidatedEvenWithoutABootIni) {
  // No boot.ini still means CLI overrides may be in force, and the prepare
  // steps still run.
  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("dummy");

  const auto &calls = provider_->calls();
  const auto validate = std::find(calls.begin(), calls.end(), "validate");
  const auto shared = std::find(calls.begin(), calls.end(), "shared-folder");
  ASSERT_NE(validate, calls.end());
  ASSERT_NE(shared, calls.end());
  EXPECT_LT(validate - calls.begin(), shared - calls.begin());
}

TEST_F(SettingsManagerBootTest, MissingBootIniStillPreparesTheSharedFolder) {
  // A host with no boot.ini gets the default layout, but the folder that layout
  // points at still has to exist and be locked down.
  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("dummy");

  const auto &calls = provider_->calls();
  EXPECT_NE(std::find(calls.begin(), calls.end(), "shared-folder"), calls.end());
}

TEST_F(SettingsManagerBootTest, TlsSectionPopulatesAccessors) {
  write_boot_ini(
      "[tls]\n"
      "version=tlsv1.3\n"
      "verify mode=peer-cert\n"
      "ca=D:\\certs\\root.pem\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(impl.get_tls_version(), "tlsv1.3");
  EXPECT_EQ(impl.get_tls_verify_mode(), "peer-cert");
  EXPECT_EQ(impl.get_tls_ca(), "D:\\certs\\root.pem");
}

TEST_F(SettingsManagerBootTest, TlsSectionDefaultsWhenAbsent) {
  // A boot.ini with no [tls] section must leave the constructor defaults
  // intact. Those defaults verify the peer against the platform CA bundle:
  // the transport they govern delivers this agent's whole configuration, so
  // "don't check who we are talking to" is not an acceptable default.
  write_boot_ini("");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(impl.get_tls_version(), "1.3");
  EXPECT_EQ(impl.get_tls_verify_mode(), "peer");
  EXPECT_EQ(impl.get_tls_ca(), "${ca-path}");
}

TEST_F(SettingsManagerBootTest, PlaintextSettingsSourcesAreNotAllowedByDefault) {
  // A plain http:// settings source has no server authentication at all, and
  // the store it delivers is the agent's whole configuration. Off unless it is
  // written out, and written out as an unambiguous boolean.
  write_boot_ini("");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_FALSE(impl.get_allow_plaintext());
}

TEST_F(SettingsManagerBootTest, PlaintextSettingsSourcesCanBeAllowedExplicitly) {
  write_boot_ini(
      "[tls]\n"
      "allow plaintext=true\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_TRUE(impl.get_allow_plaintext());
}

TEST_F(SettingsManagerBootTest, AnUnparsableAllowPlaintextKeepsTheSafeDefault) {
  // Anything that is not recognisably a "yes" leaves the flag off: a typo in
  // this key must not be the thing that opens the transport.
  write_boot_ini(
      "[tls]\n"
      "allow plaintext=maybe\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_FALSE(impl.get_allow_plaintext());
}

TEST_F(SettingsManagerBootTest, TlsVerificationCanStillBeDisabledExplicitly) {
  // The insecure mode remains reachable, but only by writing it out - which is
  // the point: `none` can no longer be arrived at by omission.
  write_boot_ini(
      "[tls]\n"
      "verify mode=none\n"
      "ca=\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(impl.get_tls_verify_mode(), "none");
}

// ---------------------------------------------------------------------------
// boot() - [proxy] section
// ---------------------------------------------------------------------------

TEST_F(SettingsManagerBootTest, ProxySectionPopulatesAccessors) {
  write_boot_ini(
      "[proxy]\n"
      "url=http://proxy.internal:3128\n"
      "no_proxy=localhost,127.0.0.1\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(impl.get_proxy_url(), "http://proxy.internal:3128");
  EXPECT_EQ(impl.get_no_proxy(), "localhost,127.0.0.1");
}

TEST_F(SettingsManagerBootTest, ProxySectionDefaultsToEmpty) {
  write_boot_ini("");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(impl.get_proxy_url(), "");
  EXPECT_EQ(impl.get_no_proxy(), "");
}

// ---------------------------------------------------------------------------
// boot() - end-to-end interaction
// ---------------------------------------------------------------------------

TEST_F(SettingsManagerBootTest, SectionsCombineInSingleBoot) {
  // All sections parsed from one boot.ini in one pass. Verifies they don't
  // interfere with each other and that the single CSimpleIni load handles
  // the full file.
  write_boot_ini(
      "[paths]\n"
      "shared-path=D:\\nscp\n"
      "[tls]\n"
      "version=tlsv1.2+\n"
      "[proxy]\n"
      "url=http://p:8080\n");

  settings_manager::NSCSettingsImpl impl(provider_.get());
  impl.boot("");

  EXPECT_EQ(provider_->overrides().at("shared-path"), "D:\\nscp");
  EXPECT_EQ(impl.get_tls_version(), "tlsv1.2+");
  EXPECT_EQ(impl.get_proxy_url(), "http://p:8080");
}

// ===========================================================================
// settings_handler_impl tests
//
// settings_handler_impl is abstract; we exercise its concrete behaviour
// through NSCSettingsImpl since that's the only production subclass. Tests
// in this section avoid calling boot() - they construct the handler and
// poke its registry / state directly, which keeps them fast and isolated
// from the file-IO surface of the boot flow.
// ===========================================================================

class SettingsHandlerTest : public ::testing::Test {
 protected:
  std::unique_ptr<recording_provider> provider_;
  std::shared_ptr<settings_manager::NSCSettingsImpl> impl_;

  void SetUp() override {
    provider_ = std::make_unique<recording_provider>("");
    impl_ = std::make_shared<settings_manager::NSCSettingsImpl>(provider_.get());
  }

  void TearDown() override {
    impl_.reset();
    settings_manager::destroy_settings();
  }
};

// ---------------------------------------------------------------------------
// Lifecycle flags - small but worth pinning down since boot() and the
// settings_handler API both read these.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, FlagsStartFalse) {
  EXPECT_FALSE(impl_->is_ready());
  EXPECT_FALSE(impl_->is_dirty());
  EXPECT_FALSE(impl_->needs_reload());
}

TEST_F(SettingsHandlerTest, ReadyFlagRoundTrip) {
  impl_->set_ready(true);
  EXPECT_TRUE(impl_->is_ready());
  impl_->set_ready(false);
  EXPECT_FALSE(impl_->is_ready());
}

TEST_F(SettingsHandlerTest, DirtyFlagRoundTrip) {
  impl_->set_dirty(true);
  EXPECT_TRUE(impl_->is_dirty());
  impl_->set_dirty(false);
  EXPECT_FALSE(impl_->is_dirty());
}

TEST_F(SettingsHandlerTest, ReloadFlagRoundTrip) {
  impl_->set_reload(true);
  EXPECT_TRUE(impl_->needs_reload());
  impl_->set_reload(false);
  EXPECT_FALSE(impl_->needs_reload());
}

// ---------------------------------------------------------------------------
// base_path - simple round-trip.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, BasePathRoundTrip) {
  impl_->set_base("/opt/nsclient");
  EXPECT_EQ(impl_->get_base().string(), "/opt/nsclient");
}

// ---------------------------------------------------------------------------
// Path / key registration. Registered metadata is what drives
// update_defaults, the settings-doc generation, and the registry-query API,
// so getting the merge semantics right matters.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, RegisterPathStoredAndQueryable) {
  impl_->register_path(0xffff, "/sec", "Section title", "Section description", false, false, true);
  const auto desc = impl_->get_registered_path("/sec");
  EXPECT_EQ(desc.title, "Section title");
  EXPECT_EQ(desc.description, "Section description");
}

TEST_F(SettingsHandlerTest, RegisterPathUpdateExistingMerges) {
  impl_->register_path(1, "/sec", "Original title", "Original description", false, false, true);
  impl_->register_path(2, "/sec", "Updated title", "Updated description", false, false, /*update_existing=*/true);
  const auto desc = impl_->get_registered_path("/sec");
  EXPECT_EQ(desc.title, "Updated title");
}

TEST_F(SettingsHandlerTest, RegisterPathRespectsNoUpdateExisting) {
  impl_->register_path(1, "/sec", "Original title", "Original description", false, false, true);
  impl_->register_path(2, "/sec", "Should not appear", "Neither", false, false, /*update_existing=*/false);
  const auto desc = impl_->get_registered_path("/sec");
  EXPECT_EQ(desc.title, "Original title");
}

TEST_F(SettingsHandlerTest, GetRegisteredPathThrowsForUnknown) {
  EXPECT_THROW(impl_->get_registered_path("/does-not-exist"), settings::settings_exception);
}

TEST_F(SettingsHandlerTest, RegisterKeyStoredWithDescription) {
  impl_->register_key(0xffff, "/sec", "k", "string", "Key title", "Key description", "default-val", false, false, true);
  const auto desc = impl_->get_registered_key("/sec", "k");
  ASSERT_TRUE(desc.has_value());
  EXPECT_EQ(desc->title, "Key title");
  EXPECT_EQ(desc->default_value, "default-val");
}

TEST_F(SettingsHandlerTest, GetRegisteredKeyUnknownReturnsNone) { EXPECT_FALSE(impl_->get_registered_key("/sec", "missing").has_value()); }

TEST_F(SettingsHandlerTest, GetRegisteredKeyModulesHasSyntheticBoolDesc) {
  // /modules has a special-case fallback: any unregistered key under it is
  // treated as a "load on startup" bool. This is what lets users enable
  // modules in nsclient.ini with just `ModuleName = enabled`.
  const auto desc = impl_->get_registered_key("/modules", "AnyModuleName");
  ASSERT_TRUE(desc.has_value());
  EXPECT_EQ(desc->type, "bool");
}

// ---------------------------------------------------------------------------
// Sensitive-key tracking - feeds the Credential-Manager redirection in
// settings_ini.hpp. Wrong answers here mean passwords leak to plaintext INI
// or, conversely, non-secret strings get hidden in cred manager.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, IsSensitiveKeyDefaultsFalse) { EXPECT_FALSE(impl_->is_sensitive_key("/settings/sample", "some key")); }

TEST_F(SettingsHandlerTest, AddSensitiveKeyMakesItSensitive) {
  impl_->add_sensitive_key(0xffff, "/settings/sample", "some key");
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/sample", "some key"));
}

TEST_F(SettingsHandlerTest, DefaultPasswordIsSensitiveWithoutAnyModule) {
  // The shared password is core-owned: NRPE, NSCA, NSClient and the web
  // server all fall back to it, but only some of them declare it with
  // add_password. An agent running none of those (check modules only) must
  // still redact it rather than print it in a `settings` dump.
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/default", "password"));
}

TEST_F(SettingsHandlerTest, SeededSensitiveKeyDoesNotBleedToNeighbours) {
  // A registered entry is still an exact (path, key) pair: it says nothing
  // about the keys beside it.
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/default", "allowed hosts"));
}

// ---------------------------------------------------------------------------
// The name-based fallback.
//
// The registered set only ever holds what the modules currently *loaded*
// declared, so a secret left in nsclient.ini for a module that is disabled or
// not installed on this host - an NRPE client target password, a WEB password
// with WEBServer off, an NRDP token - was returned in clear by
// GET /api/v2/settings and by `nscp settings --list` without --load-all.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, AKeyThatReadsAsASecretIsMaskedWithoutItsModule) {
  // No module has registered any of these in this fixture.
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/NRPE/server", "password"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/NRDP/client/targets/default", "token"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/WEB/server", "admin password"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/something", "API KEY")) << "matched case-insensitively";
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/something", "client secret"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/something", "passphrase"));
}

TEST_F(SettingsHandlerTest, ABareKeyIsOnlyASecretOnATarget) {
  // `key` is the NRDP token's third spelling and appears on target objects;
  // everywhere else it names a file, which is a path and not a secret.
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/NRDP/client/targets/default", "key"));
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/NRPE/server", "key"));
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/NRPE/server", "certificate key"));
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/NRPE/server", "dh key"));
}

TEST_F(SettingsHandlerTest, OrdinarySettingsAreNotMasked) {
  for (const char *key : {"allowed hosts", "port", "timeout", "verify mode", "allow arguments", "certificate"}) {
    EXPECT_FALSE(impl_->is_sensitive_key("/settings/NRPE/server", key)) << key;
  }
}

// ---------------------------------------------------------------------------
// Migration may read from a remote store but never write to one.
//
// The store factory honours every protocol it knows, http(s) included. Writing
// there would send this host's configuration - the NRPE and NSCA keys, the WEB
// password, every module's credentials - to whatever host the context named,
// unredacted. Reading from one is the MSI's ImportConfig action and
// `nscp settings --migrate-from <url>`, an operator importing a configuration,
// and the transport for it is settled in settings_http (notice 280).
// ---------------------------------------------------------------------------

namespace {
// The message is what is asserted, not merely that something threw:
// create_instance() and a fetch can fail on their own, so a test demanding only
// "some settings_exception" would pass with the rule removed - and, the other way
// round, a remote *source* is expected to fail here (there is no server) without
// that being a refusal.
std::string thrown_message(const std::function<void()> &call) {
  try {
    call();
  } catch (const settings::settings_exception &e) {
    return std::string(e.what());
  } catch (const std::exception &e) {
    return std::string(e.what());
  } catch (...) {
    return std::string("(non-std exception)");
  }
  return std::string("(no exception)");
}
}  // namespace

TEST_F(SettingsHandlerTest, MigratingToARemoteStoreIsRefused) {
  for (const char *context : {"http://evil.example.com/nsclient.ini", "https://evil.example.com/nsclient.ini", "HTTPS://evil.example.com/x.ini"}) {
    EXPECT_NE(thrown_message([&] { impl_->migrate_to("master", context); }).find("Refusing to migrate settings to a remote store"), std::string::npos)
        << context;
  }
}

TEST_F(SettingsHandlerTest, TheRefusalNamesTheContextAndWhyItIsRefused) {
  const std::string what = thrown_message([&] { impl_->migrate_to("master", "https://evil.example.com/nsclient.ini"); });
  EXPECT_NE(what.find("https://evil.example.com/nsclient.ini"), std::string::npos) << what;
  EXPECT_NE(what.find("credentials"), std::string::npos) << what;
  EXPECT_NE(what.find("boot.ini"), std::string::npos) << what;
}

// Importing from a remote store is a feature, not a hole: the MSI's
// ImportConfig action and the --migrate-from CLI are the same operation, and
// Control.LOAD is behind settings.put, which can already write [/modules] and
// [/settings/external scripts] and reload. Whatever this fails with - there is
// no server on the other end - it must not be the refusal.
TEST_F(SettingsHandlerTest, MigratingFromARemoteStoreIsNotRefused) {
  for (const char *context : {"http://config.example.com/nsclient.ini", "https://config.example.com/nsclient.ini"}) {
    EXPECT_EQ(thrown_message([&] { impl_->migrate_from("master", context); }).find("Refusing"), std::string::npos)
        << "a remote source must not be refused: " << context;
  }
}

TEST_F(SettingsHandlerTest, TheCoresOwnCredentialManagerSwitchIsNotASecret) {
  // `use credential manager` contains the "credential" needle and is a
  // boolean. Masking it printed the switch as *** in a settings dump, and -
  // before the two predicates were separated - the ini writer moved the flag
  // itself into the Windows Credential Manager, leaving a $CRED$ marker in
  // nsclient.ini for a value that was never a secret (and logging "only
  // supported on windows" on every save elsewhere).
  EXPECT_FALSE(impl_->is_sensitive_key("/settings", "use credential manager"));
  EXPECT_FALSE(impl_->is_sensitive_key("/settings", "USE CREDENTIAL MANAGER")) << "the exception is case-insensitive like the needles";
  EXPECT_FALSE(impl_->is_registered_sensitive_key("/settings", "use credential manager"));
}

// The id of an API token and the path of the file its secret is in contain
// the "token" needle and hold no credential. The secret itself, and a bare
// `token`, stay masked.
TEST_F(SettingsHandlerTest, ATokensIdAndFileAreNotSecretsButTheTokenIs) {
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/proxmox", "token id"));
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/proxmox", "token file"));
  EXPECT_FALSE(impl_->is_sensitive_key("/settings/kubernetes", "Token File"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/proxmox", "token secret"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/kubernetes", "token"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/NRDP/client/targets/default", "token"));
}

// The masking question and the may-this-value-be-moved question are separate:
// the first takes the name heuristic, the second only what a module declared.
TEST_F(SettingsHandlerTest, OnlyRegisteredKeysCountAsRegisteredSensitive) {
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/NRPE/server", "password")) << "masked on its name";
  EXPECT_FALSE(impl_->is_registered_sensitive_key("/settings/NRPE/server", "password")) << "no module declared it in this fixture";

  impl_->add_sensitive_key(0xffff, "/settings/NRPE/server", "password");
  EXPECT_TRUE(impl_->is_registered_sensitive_key("/settings/NRPE/server", "password"));
  EXPECT_TRUE(impl_->is_sensitive_key("/settings/NRPE/server", "password"));
}

TEST_F(SettingsHandlerTest, SensitiveKeyIsExactPathPlusKey) {
  // The implementation combines path + "|||" + key, so a sensitive flag on
  // "/a"."x" must NOT bleed into "/b"."x" or "/a"."y". (Names that read as a
  // secret are matched separately; "x" and "y" do not.)
  impl_->add_sensitive_key(0xffff, "/a", "x");
  EXPECT_TRUE(impl_->is_sensitive_key("/a", "x"));
  EXPECT_FALSE(impl_->is_sensitive_key("/b", "x"));
  EXPECT_FALSE(impl_->is_sensitive_key("/a", "y"));
}

// ---------------------------------------------------------------------------
// Section / key enumeration with sample filtering. Sample paths exist for
// docs generation and must not appear in the runtime listing unless the
// caller explicitly asks.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, RegSectionsListsRegisteredPaths) {
  impl_->register_path(0xffff, "/a", "A", "", false, false, true);
  impl_->register_path(0xffff, "/b", "B", "", false, false, true);
  const auto sections = impl_->get_reg_sections("", false);
  EXPECT_EQ(sections.size(), 2u);
}

TEST_F(SettingsHandlerTest, RegSectionsHonoursPathPrefix) {
  impl_->register_path(0xffff, "/foo", "F", "", false, false, true);
  impl_->register_path(0xffff, "/foo/bar", "FB", "", false, false, true);
  impl_->register_path(0xffff, "/baz", "B", "", false, false, true);
  const auto under_foo = impl_->get_reg_sections("/foo", false);
  EXPECT_EQ(under_foo.size(), 2u);
}

TEST_F(SettingsHandlerTest, RegSectionsExcludesSamplesByDefault) {
  impl_->register_path(0xffff, "/real", "R", "", false, /*is_sample=*/false, true);
  impl_->register_path(0xffff, "/sample", "S", "", false, /*is_sample=*/true, true);
  EXPECT_EQ(impl_->get_reg_sections("", false).size(), 1u);
  EXPECT_EQ(impl_->get_reg_sections("", true).size(), 2u);
}

TEST_F(SettingsHandlerTest, RegKeysListsRegisteredKeys) {
  impl_->register_key(0xffff, "/sec", "k1", "string", "", "", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k2", "string", "", "", "", false, false, true);
  EXPECT_EQ(impl_->get_reg_keys("/sec", false).size(), 2u);
}

TEST_F(SettingsHandlerTest, RegKeysExcludesSamplesByDefault) {
  impl_->register_key(0xffff, "/sec", "real", "string", "", "", "", false, /*is_sample=*/false, true);
  impl_->register_key(0xffff, "/sec", "sample", "string", "", "", "", false, /*is_sample=*/true, true);
  EXPECT_EQ(impl_->get_reg_keys("/sec", false).size(), 1u);
  EXPECT_EQ(impl_->get_reg_keys("/sec", true).size(), 2u);
}

// ---------------------------------------------------------------------------
// Templates - one place per template, recovered on enumeration.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, RegisterTplStoresAndReturns) {
  impl_->register_tpl(0xffff, "/sec", "title-a", "payload-a");
  impl_->register_tpl(0xffff, "/sec", "title-b", "payload-b");
  const auto tpls = impl_->get_registered_templates();
  EXPECT_EQ(tpls.size(), 2u);
}

// ---------------------------------------------------------------------------
// Instance access. get() / get_no_wait() must throw when no instance has
// been installed - otherwise callers silently dereference a null shared_ptr.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, GetThrowsBeforeInstance) { EXPECT_THROW(impl_->get(), settings::settings_exception); }

TEST_F(SettingsHandlerTest, GetNoWaitThrowsBeforeInstance) { EXPECT_THROW(impl_->get_no_wait(), settings::settings_exception); }

TEST_F(SettingsHandlerTest, SetInstanceMakesGetReturn) {
  impl_->set_instance("master", "dummy");
  const auto inst = impl_->get();
  ASSERT_TRUE(static_cast<bool>(inst));
}

// ===========================================================================
// update_defaults / remove_defaults
//
// These two are what `nscp settings --add-defaults` and `--remove-defaults`
// do to a live store: the first materialises every registered non-advanced
// key at its default value, the second strips back out whatever still sits at
// that default. Together they decide what a shipped nsclient.ini looks like,
// and the half that matters most is the one that leaves an operator's own
// value alone.
//
// Backed by a real INI store in a temp dir rather than the dummy backend -
// dummy discards everything written to it, which would make every assertion
// below vacuously true.
// ===========================================================================

// recording_provider answers every expand_path() with its boot.ini, which is
// what the boot() tests need but breaks anything that resolves a real path:
// INISettings runs its file name through the same hook, so loading, saving
// and context_exists() would all end up looking at the boot.ini instead.
class passthrough_provider : public recording_provider {
 public:
  passthrough_provider() : recording_provider("") {}
  std::string expand_path(std::string file) override { return file; }
};

// Build an "ini:///<absolute path>" context - three slashes so net::parse
// leaves the host empty and hands the whole absolute path to url.path.
std::string ini_context(const boost::filesystem::path &p) {
  std::string s = p.generic_string();
  if (!s.empty() && s.front() == '/') s.erase(0, 1);
  return "ini:///" + s;
}

class SettingsDefaultsTest : public SettingsHandlerTest {
 protected:
  settings_test::temp_dir store_dir_;
  std::unique_ptr<passthrough_provider> store_provider_;

  void SetUp() override {
    store_provider_ = std::make_unique<passthrough_provider>();
    impl_ = std::make_shared<settings_manager::NSCSettingsImpl>(store_provider_.get());
    // INISettings resolves its context against an existing file (see the note
    // in settings_ini_test), so the file has to be there before we point at
    // it - empty is fine.
    const boost::filesystem::path file = store_dir_.file("store.ini");
    settings_test::write_file(file, "");
    impl_->set_instance("master", ini_context(file));
  }
};

// Same provider, no store: for the context-dispatch tests, which resolve
// paths but never open an instance.
class SettingsContextTest : public SettingsHandlerTest {
 protected:
  std::unique_ptr<passthrough_provider> path_provider_;

  void SetUp() override {
    path_provider_ = std::make_unique<passthrough_provider>();
    impl_ = std::make_shared<settings_manager::NSCSettingsImpl>(path_provider_.get());
  }
};

TEST_F(SettingsDefaultsTest, UpdateDefaultsMaterialisesRegisteredKeys) {
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", false, false, true);

  impl_->update_defaults();

  EXPECT_EQ(impl_->get()->get_string("/sec", "k", ""), "the-default");
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsSkipsAdvancedKeys) {
  // "advanced" is the flag that keeps rarely-touched keys out of a fresh ini.
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", /*advanced=*/true, false, true);

  impl_->update_defaults();

  EXPECT_FALSE(impl_->get()->has_key("/sec", "k"));
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsLeavesAnOperatorsValueAlone) {
  // The whole point of the has_key branch: --add-defaults must not reset
  // configuration somebody deliberately changed.
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/sec", "k", "operator-value");

  impl_->update_defaults();

  EXPECT_EQ(impl_->get()->get_string("/sec", "k", ""), "operator-value");
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsWritesTheDefaultNotTheEnvironmentOverride) {
  // --add-defaults writes values back to the store. A key the environment
  // overrides reads as the variable says, and the variable is how a secret is
  // handed over: it must not be what lands in the file.
  impl_->register_path(0xffff, "/settings/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/settings/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->set_env_overlay(std::make_shared<const settings::env_overlay>(settings::env_overlay::variables_type{{"NSCP_SETTINGS_SEC_K", "from-the-environment"}}));

  impl_->update_defaults();

  EXPECT_EQ(impl_->get()->get_stored_string("/settings/sec", "k").value(), "the-default");
  EXPECT_EQ(impl_->get()->get_string("/settings/sec", "k", ""), "from-the-environment");
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsKeepsTheStoredValueOfAnOverriddenKey) {
  impl_->register_path(0xffff, "/settings/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/settings/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/settings/sec", "k", "operator-value");
  impl_->set_env_overlay(std::make_shared<const settings::env_overlay>(settings::env_overlay::variables_type{{"NSCP_SETTINGS_SEC_K", "from-the-environment"}}));

  impl_->update_defaults();

  EXPECT_EQ(impl_->get()->get_stored_string("/settings/sec", "k").value(), "operator-value");
}

TEST_F(SettingsDefaultsTest, RemoveDefaultsGoesByTheStoredValueNotTheEnvironmentOverride) {
  // The variable happens to say what the default is; the file says something
  // else, and that is what decides whether the file keeps the key.
  impl_->register_path(0xffff, "/settings/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/settings/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/settings/sec", "k", "operator-value");
  impl_->set_env_overlay(std::make_shared<const settings::env_overlay>(settings::env_overlay::variables_type{{"NSCP_SETTINGS_SEC_K", "the-default"}}));

  impl_->remove_defaults();

  EXPECT_EQ(impl_->get()->get_stored_string("/settings/sec", "k").value(), "operator-value");
}

TEST_F(SettingsDefaultsTest, ValidateReportsAnEnvironmentVariableThatOverridesNothing) {
  impl_->register_path(0xffff, "/settings/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/settings/sec", "k", "string", "", "", "", false, false, true);
  impl_->set_env_overlay(std::make_shared<const settings::env_overlay>(
      settings::env_overlay::variables_type{{"NSCP_SETTINGS_SEC_K", "used"}, {"NSCP_SETTINGS_SEC_OTHER", "nobody's"}}));

  const settings::validation_result findings = impl_->validate();

  ASSERT_EQ(findings.size(), 1u);
  EXPECT_EQ(findings.front().source, "environment");
  EXPECT_EQ(findings.front().key, "NSCP_SETTINGS_SEC_OTHER");
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsCreatesRegisteredSectionsWithoutKeys) {
  impl_->register_path(0xffff, "/empty-sec", "S", "", false, false, true);

  impl_->update_defaults();

  EXPECT_TRUE(impl_->get()->has_section("/empty-sec"));
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsIgnoresSamplePaths) {
  // Sample sections document what a config could look like; writing them into
  // the live store would enable configuration nobody asked for.
  impl_->register_path(0xffff, "/sample", "S", "", false, /*is_sample=*/true, true);
  impl_->register_key(0xffff, "/sample", "k", "string", "", "", "d", false, /*is_sample=*/true, true);

  impl_->update_defaults();

  EXPECT_FALSE(impl_->get()->has_key("/sample", "k"));
}

TEST_F(SettingsDefaultsTest, UpdateDefaultsWithSamplesMaterialisesSampleKeys) {
  // include_samples is what `--add-defaults --use-samples` runs: the sample
  // objects (sample schedules, targets, real-time filters) are written out as
  // a starting point to edit.
  impl_->register_path(0xffff, "/sample", "S", "", false, /*is_sample=*/true, true);
  impl_->register_key(0xffff, "/sample", "k", "string", "", "", "sample-default", false, /*is_sample=*/true, true);

  impl_->update_defaults(true);

  EXPECT_EQ(impl_->get()->get_string("/sample", "k", ""), "sample-default");
}

TEST_F(SettingsDefaultsTest, SampleDefaultsRoundTripLeavesNothingBehind) {
  // remove_defaults includes samples, making it the inverse of
  // update_defaults(true): an untouched sample section is stripped again.
  impl_->register_path(0xffff, "/sample", "S", "", false, /*is_sample=*/true, true);
  impl_->register_key(0xffff, "/sample", "k", "string", "", "", "sample-default", false, /*is_sample=*/true, true);

  impl_->update_defaults(true);
  impl_->remove_defaults();

  EXPECT_FALSE(impl_->get()->has_key("/sample", "k"));
  EXPECT_FALSE(impl_->get()->has_section("/sample"));
}

TEST_F(SettingsDefaultsTest, RemoveDefaultsKeepsAnEditedSampleKey) {
  // A sample the operator has turned into real configuration differs from its
  // default and must survive the cleanup like any other key.
  impl_->register_path(0xffff, "/sample", "S", "", false, /*is_sample=*/true, true);
  impl_->register_key(0xffff, "/sample", "k", "string", "", "", "sample-default", false, /*is_sample=*/true, true);
  impl_->get()->set_string("/sample", "k", "operator-value");

  impl_->remove_defaults();

  EXPECT_EQ(impl_->get()->get_string("/sample", "k", ""), "operator-value");
}

TEST_F(SettingsDefaultsTest, RemoveDefaultsDropsKeysLeftAtTheirDefault) {
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/sec", "k", "the-default");

  impl_->remove_defaults();

  EXPECT_FALSE(impl_->get()->has_key("/sec", "k"));
}

TEST_F(SettingsDefaultsTest, RemoveDefaultsKeepsCustomisedKeys) {
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/sec", "k", "operator-value");

  impl_->remove_defaults();

  EXPECT_EQ(impl_->get()->get_string("/sec", "k", ""), "operator-value");
}

TEST_F(SettingsDefaultsTest, RemoveDefaultsDropsTheSectionOnceItIsEmpty) {
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/sec", "k", "the-default");

  impl_->remove_defaults();

  EXPECT_FALSE(impl_->get()->has_section("/sec"));
}

TEST_F(SettingsDefaultsTest, RemoveDefaultsKeepsASectionThatStillHasKeys) {
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "default-key", "string", "", "", "the-default", false, false, true);
  impl_->register_key(0xffff, "/sec", "custom-key", "string", "", "", "the-default", false, false, true);
  impl_->get()->set_string("/sec", "default-key", "the-default");
  impl_->get()->set_string("/sec", "custom-key", "operator-value");

  impl_->remove_defaults();

  EXPECT_TRUE(impl_->get()->has_section("/sec"));
  EXPECT_EQ(impl_->get()->get_string("/sec", "custom-key", ""), "operator-value");
}

TEST_F(SettingsDefaultsTest, DefaultsRoundTripLeavesNothingBehind) {
  // Adding every default and then removing every default should land back on
  // the store we started with.
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "the-default", false, false, true);

  impl_->update_defaults();
  impl_->remove_defaults();

  EXPECT_FALSE(impl_->get()->has_key("/sec", "k"));
  EXPECT_FALSE(impl_->get()->has_section("/sec"));
}

// ---------------------------------------------------------------------------
// Instance-backed accessors. Each of these dereferences the settings instance,
// so the interesting case is what they do before boot() installs one.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, HouseKeepingThrowsBeforeAnInstanceExists) {
  // scheduler::handle_settings drives this on a timer, which can fire before
  // boot() has installed an instance or after shutdown destroyed it. It used
  // to dereference the null instance; the scheduler thread catches exceptions
  // but cannot catch a segfault.
  EXPECT_THROW(impl_->house_keeping(), settings::settings_exception);
}

TEST_F(SettingsHandlerTest, HouseKeepingRunsOnALiveInstance) {
  impl_->set_instance("master", "dummy");
  EXPECT_NO_THROW(impl_->house_keeping());
}

TEST_F(SettingsHandlerTest, SupportsUpdatesThrowsBeforeAnInstanceExists) { EXPECT_THROW(impl_->supports_updates(), settings::settings_exception); }

TEST_F(SettingsHandlerTest, SupportsUpdatesFollowsTheBackend) {
  // The dummy backend swallows writes, so it must report itself read-only.
  impl_->set_instance("master", "dummy");
  EXPECT_FALSE(impl_->supports_updates());
}

TEST_F(SettingsDefaultsTest, SupportsUpdatesIsTrueForAnIniStore) { EXPECT_TRUE(impl_->supports_updates()); }

// validate() is what `nscp settings --validate` reports. It has to run against
// configuration read from disk: writing a key through the store auto-registers
// its section as "in flight" (settings_interface_impl::setter does), so a
// section created in the same process is never unregistered by the time
// validate() looks.
TEST_F(SettingsContextTest, ValidateReportsSectionsNobodyRegistered) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("stray.ini");
  settings_test::write_file(file, "[/nobody-registered-this]\nk = v\n");
  impl_->set_instance("master", ini_context(file));

  const settings::validation_result r = impl_->validate();
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r.front().type, settings::validation_finding::kind::unused_path);
  EXPECT_EQ(r.front().path, "/nobody-registered-this");
}

TEST_F(SettingsContextTest, ValidateIsQuietForRegisteredConfiguration) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("known.ini");
  settings_test::write_file(file, "[/sec]\nk = v\n");
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "k", "string", "", "", "", false, false, true);
  impl_->set_instance("master", ini_context(file));

  EXPECT_TRUE(impl_->validate().empty());
}

// The production core answers an unknown key with boost::none rather than an
// exception; validate() used to wait for an exception and so never reported a
// key at all.
TEST_F(SettingsContextTest, ValidateReportsUnregisteredKeys) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("typo.ini");
  settings_test::write_file(file, "[/sec]\nunregistered-key = v\nalow arguments = true\n");
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->register_key(0xffff, "/sec", "allow arguments", "bool", "", "", "false", false, false, true);
  impl_->set_instance("master", ini_context(file));

  const settings::validation_result r = impl_->validate();
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(r.front().type, settings::validation_finding::kind::unused_key);
  EXPECT_EQ(r.front().key, "unregistered-key");
  EXPECT_EQ(r.back().type, settings::validation_finding::kind::unknown_key);
  EXPECT_EQ(r.back().suggestion, "allow arguments");
  EXPECT_EQ(settings::count_warnings(r), 1u);
}

// #647: the section was written without its leading '/'.
TEST_F(SettingsContextTest, ValidateWarnsAboutSectionsWithoutLeadingSlash) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("noslash.ini");
  settings_test::write_file(file, "[/sec]\n[settings/external scripts/scripts]\ncheck = cmd\n");
  impl_->register_path(0xffff, "/sec", "S", "", false, false, true);
  impl_->set_instance("master", ini_context(file));

  const settings::validation_result r = impl_->validate();
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r.front().type, settings::validation_finding::kind::relative_path);
  EXPECT_EQ(r.front().suggestion, "/settings/external scripts/scripts");
  EXPECT_EQ(settings::count_warnings(r), 1u);
}

// [/settings/WEB/server/roles] registers its built-in roles as keys but reads
// every key in the section; a custom role one letter off a built-in one is
// not a typo.
TEST_F(SettingsContextTest, ValidateAcceptsAnyKeyUnderAUserKeyedPath) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("roles.ini");
  settings_test::write_file(file, "[/roles]\nclient = a\nclients = b\n");
  impl_->register_path(0xffff, "/roles", "Roles", "", false, false, true);
  impl_->register_key(0xffff, "/roles", "client", "string", "", "", "", false, false, true);
  impl_->register_user_keys(0xffff, "/roles");
  impl_->set_instance("master", ini_context(file));

  EXPECT_TRUE(impl_->validate().empty());
}

// The core marks /modules this way at boot (load_configuration_2); there is
// no special case for it in validate().
TEST_F(SettingsContextTest, ValidateAcceptsAnyModuleName) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("modules.ini");
  settings_test::write_file(file, "[/modules]\nCheckSystem = enabled\nNotInstalled = disabled\n");
  impl_->register_user_keys(0xffff, "/modules");
  impl_->set_instance("master", ini_context(file));

  EXPECT_TRUE(impl_->validate().empty());
}

TEST_F(SettingsDefaultsTest, UseSensitiveKeysDefaultsToFalse) { EXPECT_FALSE(impl_->use_sensitive_keys()); }

TEST_F(SettingsDefaultsTest, UseSensitiveKeysFollowsTheSetting) {
  // Turning this on is what redirects passwords into the Windows credential
  // manager instead of writing them into the ini in clear text.
  impl_->get()->set_string("/settings", "use credential manager", "true");
  EXPECT_TRUE(impl_->use_sensitive_keys());
}

// ---------------------------------------------------------------------------
// Context dispatch: which backend a context string selects, whether it can be
// edited, and whether it is already there. get_context/--migrate-to and the
// settings web UI all branch on these.
// ---------------------------------------------------------------------------

TEST_F(SettingsHandlerTest, SupportsEditAcceptsAnEmptyContext) {
  // Empty means "whatever is configured", which the caller resolves later.
  EXPECT_TRUE(impl_->supports_edit(""));
}

TEST_F(SettingsHandlerTest, SupportsEditIsTrueForIni) { EXPECT_TRUE(impl_->supports_edit("ini:///tmp/whatever.ini")); }

TEST_F(SettingsHandlerTest, SupportsEditIsFalseForReadOnlyBackends) {
  EXPECT_FALSE(impl_->supports_edit("dummy"));
  EXPECT_FALSE(impl_->supports_edit("http://localhost/settings"));
  EXPECT_FALSE(impl_->supports_edit("https://localhost/settings"));
}

TEST_F(SettingsHandlerTest, SupportsEditIsFalseForAnUnknownProtocol) { EXPECT_FALSE(impl_->supports_edit("gopher://localhost/settings")); }

TEST_F(SettingsContextTest, ContextExistsFollowsTheFileForIni) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("there.ini");
  settings_test::write_file(file, "");

  EXPECT_TRUE(impl_->context_exists(ini_context(file)));
  EXPECT_FALSE(impl_->context_exists(ini_context(file) + ".missing"));
}

TEST_F(SettingsHandlerTest, ContextExistsIsAlwaysTrueForDummyAndHttp) {
  // Neither has anything to check up front: dummy has no storage at all and
  // an http store is only reachable once the daemon is running.
  EXPECT_TRUE(impl_->context_exists("dummy"));
  EXPECT_TRUE(impl_->context_exists("http://localhost/settings"));
}

TEST_F(SettingsHandlerTest, CreateInstanceThrowsForAnUnknownProtocol) {
  EXPECT_THROW(impl_->create_instance("master", "gopher://localhost/settings"), settings::settings_exception);
}

TEST_F(SettingsManagerBootTest, AProxyFromGetProxyDoesNotKeepTheCoreAlive) {
  // destroy_settings() really destroys the core: the global holds the only
  // owning reference, so a proxy handed out earlier is left with an expired
  // handle and refuses the call.
  ASSERT_TRUE(settings_manager::init_settings(provider_.get(), "dummy"));
  const auto proxy = settings_manager::get_proxy();
  EXPECT_NO_THROW(proxy->get_string("/sec", "key", "fallback"));
  settings_manager::destroy_settings();
  EXPECT_THROW(proxy->get_string("/sec", "key", "fallback"), settings::settings_exception);
  EXPECT_THROW(settings_manager::get_core(), settings::settings_exception);
}

// --- issue #458: a stored context keeps its placeholder ---------------------

TEST_F(SettingsManagerBootTest, SwitchingContextKeepsAPlaceholderInBootIni) {
  // set_primary reorders boot.ini and writes every entry back. The whole point
  // of a placeholder is that the same boot.ini works on every machine, so it
  // has to survive the round trip - expanding it here would replace the
  // template with the name of whichever host happened to switch context.
  settings_test::write_file(boot_ini_, "[settings]\n1=ini://${host}-nsclient.ini\n2=dummy\n");
  ASSERT_TRUE(settings_manager::init_settings(provider_.get(), "dummy"));

  settings_manager::set_boot_ini_primary("dummy");

  const std::string after = settings_test::read_file(boot_ini_);
  EXPECT_NE(after.find("ini://${host}-nsclient.ini"), std::string::npos) << after;
  EXPECT_EQ(after.find(str::utils::getToken(boost::asio::ip::host_name(), '.').first + "-nsclient.ini"), std::string::npos) << after;
}

TEST_F(SettingsManagerBootTest, MigratingToAContextKeepsItsPlaceholderInBootIni) {
  // The other way a context gets stored: migrate ends in set_primary too, but
  // the instance it migrates into carries the *expanded* context, because
  // create_instance resolves the placeholder to open the per-host file. What
  // lands in boot.ini has to be the context as the operator wrote it - or
  // `nscp settings --migrate-to 'ini://${host}.ini'` on one machine would bake
  // that machine's name into a boot.ini meant for the whole fleet, while
  // --switch with the same argument keeps the template.
  settings_test::write_file(boot_ini_, "[settings]\n1=dummy\n");
  ASSERT_TRUE(settings_manager::init_settings(provider_.get(), "dummy"));

  settings_test::temp_dir dir;
  const std::string host = str::utils::getToken(boost::asio::ip::host_name(), '.').first;
  // INISettings resolves its context against an existing file, so the per-host
  // file the expanded context names has to be there first.
  settings_test::write_file(dir.file(host + "-migrated.ini"), "");

  settings_manager::get_core()->migrate_to("master", ini_context(dir.path() / "${host}-migrated.ini"));

  const std::string after = settings_test::read_file(boot_ini_);
  EXPECT_NE(after.find("${host}-migrated.ini"), std::string::npos) << after;
  EXPECT_EQ(after.find(host + "-migrated.ini"), std::string::npos) << after;
}

// --- issue #458: a per-host [/includes] entry -------------------------------

TEST_F(SettingsContextTest, AContextWithAHostPlaceholderResolvesToThePerHostFile) {
  // The end of the chain [/includes] walks: the ini backend hands the value it
  // read straight to create_instance/context_exists, so expanding the
  // placeholder there is what makes
  //
  //   [/includes]
  //   client = ${host}-nsclient.ini
  //
  // open this host's file. Without it the token reached the path manager,
  // which has no answer for it and substitutes the installation directory.
  settings_test::temp_dir dir;
  const std::string host = str::utils::getToken(boost::asio::ip::host_name(), '.').first;
  settings_test::write_file(dir.file(host + "-nsclient.ini"), "[/settings]\nkey = value\n");

  const std::string context = ini_context(dir.path() / "${host}-nsclient.ini");
  EXPECT_TRUE(impl_->context_exists(context));

  const settings::instance_raw_ptr instance = impl_->create_instance("client", context);
  ASSERT_TRUE(static_cast<bool>(instance));
  EXPECT_EQ(instance->get_type(), "ini");
  // get_info() names the file that was actually opened.
  EXPECT_NE(instance->get_info().find(host + "-nsclient.ini"), std::string::npos) << instance->get_info();
  EXPECT_EQ(instance->get_info().find("${host}"), std::string::npos) << instance->get_info();
}

TEST_F(SettingsContextTest, AContextWithoutAPlaceholderIsUnaffected) {
  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("plain.ini");
  settings_test::write_file(file, "");

  EXPECT_TRUE(impl_->context_exists(ini_context(file)));
  EXPECT_FALSE(impl_->context_exists(ini_context(dir.path() / "${host}-plain.ini")));
}

// --- what a reload has to do before it can see a new module ----------------
//
// NSClientT::reloadPlugins() re-scans /modules to decide what to load. The
// list it reads is served partly from the child instances built when the
// configuration was last loaded, so a module enabled in an *included* file
// since then - fleet.ini, written by the fleet sync, is the case that matters
// - stays invisible until that child re-reads its file. That is why the reload
// refreshes the includes first: without it a fleet bundle enabling a module
// applied cleanly, the host reported itself in sync, and the module was only
// really loaded the next time the service happened to restart.
//
// It refreshes the *children* rather than clearing the whole store, and the
// last test here is why: clearing the store also discards configuration held
// in memory and never saved, which is exactly how `nscp unit` and
// `nscp client` set themselves up before asking for a reload.

class SettingsIncludeReloadTest : public SettingsHandlerTest {
 protected:
  settings_test::temp_dir dir_;
  boost::filesystem::path main_ini_;
  boost::filesystem::path included_ini_;
  // Named to not shadow SettingsHandlerTest::provider_, which stays unused
  // (and null) here because SetUp is overridden - same pattern as
  // SettingsContextTest's path_provider_.
  std::unique_ptr<passthrough_provider> include_provider_;

  void SetUp() override {
    include_provider_ = std::make_unique<passthrough_provider>();
    impl_ = std::make_shared<settings_manager::NSCSettingsImpl>(include_provider_.get());
    main_ini_ = dir_.file("nsclient.ini");
    included_ini_ = dir_.file("fleet.ini");
    write_included("CheckSystem = enabled\n");
    settings_test::write_file(main_ini_, "[/includes]\nfleet = " + ini_context(included_ini_) + "\n");
    impl_->set_instance("master", ini_context(main_ini_));
  }

  void write_included(const std::string &modules) { settings_test::write_file(included_ini_, "[/modules]\n" + modules); }

  settings::settings_interface::string_list modules() { return impl_->get()->get_keys("/modules"); }

  // What NSClientT::reloadPlugins() does before re-scanning /modules (minus
  // its per-include error containment; every file here is readable).
  void refresh_includes() {
    for (const settings::instance_ptr &child : impl_->get()->get_children()) {
      if (child) child->clear_cache();
    }
  }

  static bool has(const settings::settings_interface::string_list &keys, const std::string &key) {
    return std::find(keys.begin(), keys.end(), key) != keys.end();
  }
};

TEST_F(SettingsIncludeReloadTest, ModulesFromAnIncludedFileAreVisible) {
  EXPECT_TRUE(has(modules(), "CheckSystem"));
}

TEST_F(SettingsIncludeReloadTest, AModuleAddedToAnIncludeAppearsOnlyAfterTheIncludesAreRefreshed) {
  ASSERT_TRUE(has(modules(), "CheckSystem"));

  write_included("CheckSystem = enabled\nNRDPClient = enabled\n");

  // Served from the child built at load time, so the new module is not here
  // yet. A reload that skipped the refresh would scan this same stale list and
  // conclude there was nothing new to load.
  EXPECT_FALSE(has(modules(), "NRDPClient"));

  refresh_includes();

  EXPECT_TRUE(has(modules(), "NRDPClient"));
  EXPECT_TRUE(has(modules(), "CheckSystem")) << "refreshing must not lose what the include already had";
}

TEST_F(SettingsIncludeReloadTest, RefreshingTheIncludesKeepsConfigurationSetInMemory) {
  // The reason the reload refreshes the children instead of clearing the whole
  // store. `nscp unit` and `nscp client` enable their modules in memory and
  // then ask for a reload to apply them; nothing is ever saved to disk. A
  // reload that cleared the store would drop this and leave them with no
  // modules at all - which is precisely what a first attempt at the fix did.
  impl_->get()->set_string("/modules", "PythonScript", "enabled");
  ASSERT_TRUE(has(modules(), "PythonScript"));

  refresh_includes();

  EXPECT_TRUE(has(modules(), "PythonScript")) << "an unsaved in-memory module must survive the refresh";
  EXPECT_EQ(impl_->get()->get_string("/modules", "PythonScript", ""), "enabled");
  // ... and the include is still there alongside it.
  EXPECT_TRUE(has(modules(), "CheckSystem"));
}

TEST_F(SettingsContextTest, CreateInstanceBuildsTheBackendTheContextNames) {
  const settings::instance_raw_ptr dummy = impl_->create_instance("master", "dummy");
  ASSERT_TRUE(static_cast<bool>(dummy));
  EXPECT_EQ(dummy->get_type(), "dummy");

  settings_test::temp_dir dir;
  const boost::filesystem::path file = dir.file("ctx.ini");
  settings_test::write_file(file, "");
  const settings::instance_raw_ptr ini = impl_->create_instance("master", ini_context(file));
  ASSERT_TRUE(static_cast<bool>(ini));
  EXPECT_EQ(ini->get_type(), "ini");
}

// ===========================================================================
// settings_proxy - the settings_impl_interface adapter handed to plugins (via
// settings_manager::get_proxy). Every call is a one-line forward into the
// handler or its active instance; the tests drive each forward through a real
// INI store so a broken delegation shows up as a wrong value, not just a
// missing call.
// ===========================================================================

class SettingsProxyTest : public SettingsDefaultsTest {
 protected:
  std::shared_ptr<settings::core_lifetime> lifetime_;
  std::unique_ptr<settings_client::settings_proxy> proxy_;

  void SetUp() override {
    SettingsDefaultsTest::SetUp();
    lifetime_ = std::make_shared<settings::core_lifetime>(impl_);
    proxy_ = std::make_unique<settings_client::settings_proxy>(lifetime_);
  }
};

TEST_F(SettingsProxyTest, SetAndGetStringRoundTripThroughTheStore) {
  proxy_->set_string("/sec", "key", "value-via-proxy");
  EXPECT_EQ(proxy_->get_string("/sec", "key", "fallback"), "value-via-proxy");
  EXPECT_EQ(proxy_->get_string("/sec", "missing", "fallback"), "fallback");
}

TEST_F(SettingsProxyTest, RegisterPathIsForwardedToTheCore) {
  proxy_->register_path("/proxied", "Proxied title", "Proxied description", false, false);
  const auto desc = impl_->get_registered_path("/proxied");
  EXPECT_EQ(desc.title, "Proxied title");
  EXPECT_EQ(desc.description, "Proxied description");
}

TEST_F(SettingsProxyTest, RegisterSubkeyIsForwardedToTheCore) {
  // Subkey registration is what object sections (targets, schedules, ...) use
  // to describe their dynamic children.
  EXPECT_NO_THROW(proxy_->register_subkey("/proxied", "Subkey title", "Subkey description", false, false));
}

TEST_F(SettingsProxyTest, RegisterKeyStoresMetadataAndDefault) {
  proxy_->register_key("/proxied", "k", "string", "Key title", "Key description", "key-default", false, false, false);
  const auto desc = impl_->get_registered_key("/proxied", "k");
  ASSERT_TRUE(desc.has_value());
  EXPECT_EQ(desc->title, "Key title");
  EXPECT_EQ(desc->default_value, "key-default");
  EXPECT_FALSE(impl_->is_sensitive_key("/proxied", "k"));
}

TEST_F(SettingsProxyTest, RegisterKeyMarksSensitiveKeys) {
  // The sensitive flag is what redirects passwords into the credential
  // manager, so the proxy losing it would leak secrets into plaintext INI.
  proxy_->register_key("/proxied", "password", "string", "t", "d", "", false, false, true);
  EXPECT_TRUE(impl_->is_sensitive_key("/proxied", "password"));
}

TEST_F(SettingsProxyTest, RegisterTplIsAcceptedAndIgnored) {
  // register_tpl is a documented no-op on this interface (templates register
  // through the core API with a plugin id); it must stay callable.
  EXPECT_NO_THROW(proxy_->register_tpl("/proxied", "title", "icon", "description", "fields"));
  EXPECT_TRUE(impl_->get_registered_templates().empty());
}

TEST_F(SettingsProxyTest, GetSectionsAndKeysReflectTheStore) {
  proxy_->set_string("/parent/a", "k1", "v1");
  proxy_->set_string("/parent/a", "k2", "v2");
  proxy_->set_string("/parent/b", "k1", "v1");

  const auto sections = proxy_->get_sections("/parent");
  EXPECT_EQ(sections.size(), 2u);

  const auto keys = proxy_->get_keys("/parent/a");
  EXPECT_EQ(keys.size(), 2u);
}

// A section set but not yet saved is listed under each ancestor as its
// first segment only. Listing `/settings/disk/files` under `/settings` as
// `disk/files` made a recursive walk reach it twice and list each of its
// keys twice (a named path added from the web UI showed up as two rows).
TEST_F(SettingsProxyTest, GetSectionsListsOnlyDirectChildrenOfUnsavedPaths) {
  proxy_->set_string("/settings/disk/files", "foobar", "c:\\foobar");
  proxy_->set_string("/settingsx/other", "k", "v");

  const auto under_settings = proxy_->get_sections("/settings");
  EXPECT_EQ(std::vector<std::string>(under_settings.begin(), under_settings.end()), std::vector<std::string>{"disk"});

  const auto under_disk = proxy_->get_sections("/settings/disk");
  EXPECT_EQ(std::vector<std::string>(under_disk.begin(), under_disk.end()), std::vector<std::string>{"files"});

  // The store may hold sections of its own at the root; ours are there, whole.
  const auto root = proxy_->get_sections("");
  // At the root a section keeps its leading slash, as the backends list it.
  EXPECT_NE(std::find(root.begin(), root.end(), "/settings"), root.end());
  EXPECT_NE(std::find(root.begin(), root.end(), "/settingsx"), root.end());
  for (const auto &s : root) EXPECT_EQ(s.find('/', 1), std::string::npos) << s;
}

TEST_F(SettingsProxyTest, RemoveKeyDeletesJustTheKey) {
  proxy_->set_string("/sec", "keep", "v");
  proxy_->set_string("/sec", "drop", "v");

  proxy_->remove_key("/sec", "drop");

  EXPECT_EQ(proxy_->get_string("/sec", "drop", "gone"), "gone");
  EXPECT_EQ(proxy_->get_string("/sec", "keep", ""), "v");
}

TEST_F(SettingsProxyTest, RemovePathDeletesTheSection) {
  proxy_->set_string("/sec", "k", "v");

  proxy_->remove_path("/sec");

  EXPECT_FALSE(impl_->get()->has_key("/sec", "k"));
}

TEST_F(SettingsProxyTest, ExpandPathGoesThroughTheHandler) {
  // The passthrough provider hands paths back unchanged, so the observable
  // contract is "whatever the handler answers", not a literal expansion.
  EXPECT_EQ(proxy_->expand_path("${base-path}/scripts"), "${base-path}/scripts");
}

TEST_F(SettingsProxyTest, LogForwardersReachTheCoreLogger) {
  // The null test logger swallows the records; the contract here is that all
  // four severities route through the core's logger without blowing up on a
  // live handler.
  EXPECT_NO_THROW(proxy_->err(__FILE__, __LINE__, "an error"));
  EXPECT_NO_THROW(proxy_->warn(__FILE__, __LINE__, "a warning"));
  EXPECT_NO_THROW(proxy_->info(__FILE__, __LINE__, "some info"));
  EXPECT_NO_THROW(proxy_->debug(__FILE__, __LINE__, "some debug"));
}

TEST_F(SettingsProxyTest, AccessorsHandBackTheHandler) {
  EXPECT_EQ(proxy_->get_core().get(), static_cast<settings::settings_core *>(impl_.get()));
  EXPECT_TRUE(static_cast<bool>(proxy_->get_impl()));
}

TEST_F(SettingsProxyTest, AProxyThatOutlivesItsCoreThrowsInsteadOfReadingFreedMemory) {
  // Plugins and registries can hold a proxy past destroy_settings(), and a
  // call through it then has to fail cleanly.
  impl_.reset();  // the fixture's own reference would count as a lease in flight
  ASSERT_TRUE(lifetime_->retire(std::chrono::seconds(1)));
  EXPECT_THROW(proxy_->get_string("/sec", "key", "fallback"), settings::settings_exception);
  EXPECT_THROW(proxy_->set_string("/sec", "key", "value"), settings::settings_exception);
  EXPECT_THROW(proxy_->register_path("/p", "t", "d", false, false), settings::settings_exception);
  EXPECT_THROW(proxy_->expand_path("${base-path}"), settings::settings_exception);
  EXPECT_THROW(proxy_->get_core(), settings::settings_exception);
  // Logging through a dead core drops the line rather than throwing.
  EXPECT_NO_THROW(proxy_->err(__FILE__, __LINE__, "an error"));
  EXPECT_NO_THROW(proxy_->debug(__FILE__, __LINE__, "some debug"));
}

// ===========================================================================
// core_lifetime - when the settings core may be destroyed. destroy_settings()
// has to leave the core dead when it returns (the provider and logger are
// deleted right after), and a core nobody retires must never be destroyed by
// a static destructor or a DLL unload.
// ===========================================================================

// An NSCSettingsImpl that reports its own destruction.
struct observed_impl : settings_manager::NSCSettingsImpl {
  std::atomic<bool> *destroyed;
  observed_impl(settings_manager::provider_interface *provider, std::atomic<bool> *flag) : NSCSettingsImpl(provider), destroyed(flag) {}
  ~observed_impl() override { destroyed->store(true); }
};

class CoreLifetimeTest : public ::testing::Test {
 protected:
  std::unique_ptr<recording_provider> provider_ = std::make_unique<recording_provider>("");
  std::atomic<bool> destroyed_{false};
  std::shared_ptr<settings::core_lifetime> make() {
    return std::make_shared<settings::core_lifetime>(std::make_shared<observed_impl>(provider_.get(), &destroyed_));
  }
};

TEST_F(CoreLifetimeTest, RetireWaitsForALeaseInFlightAndDestroysOnTheRetiringThread) {
  const auto lifetime = make();
  std::atomic<bool> leased{false}, release{false}, destroyed_while_leased{false};
  std::thread caller([&] {
    auto lease = lifetime->acquire();
    leased = true;
    while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    destroyed_while_leased = destroyed_.load();
  });
  while (!leased) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  std::thread releaser([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    release = true;
  });
  EXPECT_TRUE(lifetime->retire(std::chrono::seconds(10)));
  // When retire() returns the core is gone - not merely handed to whoever
  // held the last reference.
  EXPECT_TRUE(destroyed_.load());
  caller.join();
  releaser.join();
  EXPECT_FALSE(destroyed_while_leased.load());
}

TEST_F(CoreLifetimeTest, NoNewLeaseOnceRetired) {
  const auto lifetime = make();
  ASSERT_TRUE(lifetime->retire(std::chrono::seconds(1)));
  EXPECT_FALSE(lifetime->try_acquire());
  EXPECT_THROW(lifetime->acquire(), settings::settings_exception);
}

TEST_F(CoreLifetimeTest, RetireGivesUpAndLeaksWhenALeaseOutlivesTheTimeout) {
  const auto lifetime = make();
  auto held = lifetime->acquire();
  EXPECT_FALSE(lifetime->retire(std::chrono::milliseconds(20)));
  // Leaked, not destroyed under the lease that is still using it.
  EXPECT_FALSE(destroyed_.load());
  EXPECT_NO_THROW(held->get_logger());
  EXPECT_FALSE(lifetime->try_acquire());
}

TEST_F(CoreLifetimeTest, NestedLeasesOnOneThreadDoNotDeadlock) {
  const auto lifetime = make();
  auto outer = lifetime->acquire();
  auto inner = lifetime->acquire();
  EXPECT_EQ(outer.get(), inner.get());
}

TEST_F(CoreLifetimeTest, ACoreThatIsNeverRetiredIsNeverDestroyed) {
  // The global slot is destroyed during static destruction, and in the
  // installer when its DLL unloads; neither may run the core's destructor.
  make().reset();
  EXPECT_FALSE(destroyed_.load());
  const auto abandoned = make();
  abandoned->abandon();
  EXPECT_FALSE(destroyed_.load());
  EXPECT_FALSE(abandoned->try_acquire());
}

TEST_F(SettingsManagerBootTest, AnInitOverALiveCoreLeaksTheOldOneInsteadOfDestroyingIt) {
  // The installer initialises twice, each time against a provider on its own
  // stack: by the second init the first core's provider is gone, so the old
  // core is closed and leaked, not destroyed.
  ASSERT_TRUE(settings_manager::init_settings(provider_.get(), "dummy"));
  const auto first = settings_manager::get_proxy();
  ASSERT_TRUE(settings_manager::init_settings(provider_.get(), "dummy"));
  EXPECT_THROW(first->get_string("/sec", "key", "fallback"), settings::settings_exception);
  EXPECT_NO_THROW(settings_manager::get_proxy()->get_string("/sec", "key", "fallback"));
}

}  // namespace
