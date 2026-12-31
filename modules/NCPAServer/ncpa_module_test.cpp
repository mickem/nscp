// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the NCPAServer module class: the settings it registers and
// reads in loadModuleEx(), the configurations the listener refuses to start
// on, and the `nscp ncpa token` subcommand, which only writes settings.
//
// The wire contract (path and argument splitting, the token check, the JSON
// bodies) has its own test in ncpa_protocol_test.cpp; this covers the plugin
// shell around it.
//
// No test here opens a socket. The settings-only loads use dontStart. The
// refusing loads use reloadStart - which, unlike dontStart, goes on to start
// the listener - and every one of them stops before the server binds: a
// `plugins` value that does not parse returns before anything is built, and
// an empty or broken certificate is refused before start(). An empty
// certificate is also what keeps a default one from being generated.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/filesystem.hpp>
#include <fstream>
#include <list>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <str/utils.hpp>
#include <string>
#include <vector>

#include "NCPAServer.h"

// Test binaries have no generated module glue, so the plugin singleton
// (normally provided by NSC_WRAP_DLL()) must be defined here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

const char *const kRoot = "/settings/NCPA/server";
const char *const kNotStarted = "The NCPA listener has NOT been started";
const char *const kHashed = "pbkdf2-sha256$100000$00112233445566778899aabbccddeeff$0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

class NcpaModule : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
  }
  void TearDown() override {
    module_.unloadModule();
    core().reset();
  }

  bool load(const NSCAPI::moduleLoadMode mode = NSCAPI::dontStart) { return module_.loadModuleEx("", mode); }

  // NSC_LOG_ERROR goes to stdout in a unit-test build, the rest to the core.
  bool logged(const std::string &needle) const { return out_.contains(needle) || nscapi::test_helpers::stub_core::instance().has_logged(needle); }

  // Run one `nscp ncpa <verb> <argv...>` invocation the way the core hands it
  // over for a module that declares its verbs under "cli": the verb as the
  // command and only the verb's own arguments.
  PB::Commands::ExecuteResponseMessage::Response cli(const std::vector<std::string> &args, bool *handled = nullptr) {
    PB::Commands::ExecuteRequestMessage::Request request;
    request.set_command(args.front());
    for (std::size_t i = 1; i < args.size(); ++i) request.add_arguments(args[i]);
    PB::Commands::ExecuteResponseMessage::Response response;
    const bool ret = args.front() == "install" ? module_.cli_install(request, &response) : module_.cli_token(request, &response);
    if (handled != nullptr) *handled = ret;
    return response;
  }

  nscapi::test_helpers::stdout_capture out_;
  NCPAServer module_;
};

}  // namespace

// ============================================================================
// The settings contract
// ============================================================================

TEST_F(NcpaModule, LoadRegistersTheServerKeysWithTheDocumentedDefaults) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for(kRoot, "port"), "5693");
  EXPECT_EQ(core().default_for(kRoot, "token"), "");
  EXPECT_EQ(core().default_for(kRoot, "backup token"), "");
  EXPECT_EQ(core().default_for(kRoot, "allow arguments"), "false");
  EXPECT_EQ(core().default_for(kRoot, "plugins"), "any");
  EXPECT_EQ(core().default_for(kRoot, "auth rate limit max failures"), "10");
  EXPECT_EQ(core().default_for(kRoot, "auth rate limit block seconds"), "60");
  EXPECT_EQ(core().default_for(kRoot, "threads"), "10");
  EXPECT_EQ(core().default_for(kRoot, "allow insecure"), "false");
}

TEST_F(NcpaModule, TlsDefaultsShareTheWebServerCertificate) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for(kRoot, "certificate"), "${certificate-path}/certificate.pem");
  EXPECT_EQ(core().default_for(kRoot, "certificate key"), "");
  EXPECT_EQ(core().default_for(kRoot, "tls version"), "1.2+");
  EXPECT_EQ(core().default_for(kRoot, "allowed ciphers"), "");
}

TEST_F(NcpaModule, LogKeysLiveInTheirOwnSubsection) {
  ASSERT_TRUE(load());

  const std::string log = std::string(kRoot) + "/log";
  EXPECT_EQ(core().default_for(log, "error"), "true");
  EXPECT_EQ(core().default_for(log, "info"), "false");
  EXPECT_EQ(core().default_for(log, "debug"), "false");
  EXPECT_FALSE(core().has_key(kRoot, "error"));
}

// The listener shares bind/allowed-hosts with the other socket servers: the
// keys are published under /settings/default, and again under the module's
// own section (where an override goes) with the same default.
TEST_F(NcpaModule, SharedServerKeysAreRegisteredUnderTheDefaultSectionToo) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for("/settings/default", "allowed hosts"), "127.0.0.1");
  EXPECT_EQ(core().default_for("/settings/default", "cache allowed hosts"), "true");
  EXPECT_TRUE(core().has_key("/settings/default", "bind to"));
  EXPECT_EQ(core().default_for(kRoot, "allowed hosts"), "127.0.0.1");
  EXPECT_TRUE(core().has_key(kRoot, "bind to"));
}

TEST_F(NcpaModule, BothTokensAreRegisteredAsSensitive) {
  ASSERT_TRUE(load());

  EXPECT_TRUE(core().is_sensitive("token"));
  EXPECT_TRUE(core().is_sensitive("backup token"));
  EXPECT_FALSE(core().is_sensitive("plugins"));
}

TEST_F(NcpaModule, LoadRegistersTheSectionPaths) {
  ASSERT_TRUE(load());

  const std::vector<std::string> &paths = core().registered_paths();
  EXPECT_NE(std::find(paths.begin(), paths.end(), kRoot), paths.end());
  EXPECT_NE(std::find(paths.begin(), paths.end(), std::string(kRoot) + "/log"), paths.end());
}

// ============================================================================
// What a dontStart load does not do
// ============================================================================

// dontStart is `nscp settings` / the docs extractor: it must load whatever
// the configuration, and must not complain about what only matters to a
// running listener.
TEST_F(NcpaModule, DontStartLoadsABrokenConfigurationSilently) {
  core().set_setting("plugins", " , ");
  core().set_setting("certificate", "");

  ASSERT_TRUE(load());
  EXPECT_FALSE(logged("NCPA:")) << out_.str();
}

// ============================================================================
// Refusing to start
// ============================================================================

TEST_F(NcpaModule, AnEmptyPluginListIsRefusedBeforeAnythingIsBuilt) {
  core().set_setting("plugins", " , ");

  ASSERT_TRUE(load(NSCAPI::reloadStart)) << "a bad value must not unload the module";
  EXPECT_TRUE(logged("'plugins' is empty"));
  EXPECT_TRUE(logged(kNotStarted));
  EXPECT_FALSE(logged("no token is configured")) << "the policy is checked first";
}

TEST_F(NcpaModule, NoCertificateIsRefusedRatherThanServedInClear) {
  core().set_setting("certificate", "");
  core().set_setting("token", "s3cret");

  ASSERT_TRUE(load(NSCAPI::reloadStart));
  EXPECT_TRUE(logged("no certificate is configured: refusing to start"));
  EXPECT_TRUE(logged(kNotStarted));
  EXPECT_FALSE(logged("no token is configured"));
}

TEST_F(NcpaModule, AMissingTokenIsReported) {
  core().set_setting("certificate", "");

  ASSERT_TRUE(load(NSCAPI::reloadStart));
  EXPECT_TRUE(logged("no token is configured under /settings/NCPA/server"));
}

// `allow insecure` covers a missing certificate only: one that is there but
// does not load must never turn into a cleartext listener.
TEST_F(NcpaModule, ACertificateThatDoesNotLoadIsRefusedEvenWhenInsecureIsAllowed) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("ncpa-test-%%%%-%%%%");
  boost::filesystem::create_directories(dir);
  const boost::filesystem::path cert = dir / "certificate.pem";
  {
    std::ofstream out(cert.string().c_str());
    out << "this is not a certificate\n";
  }
  core().set_setting("certificate", cert.string());
  core().set_setting("allow insecure", "true");
  core().set_setting("token", "s3cret");

  ASSERT_TRUE(load(NSCAPI::reloadStart));
  EXPECT_TRUE(logged("could not be loaded: refusing to start the NCPA listener in cleartext HTTP"));
  EXPECT_TRUE(logged(kNotStarted));
  EXPECT_FALSE(logged("serving UNENCRYPTED HTTP"));

  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

// A reload re-enters loadModuleEx on the live module: stopping the (absent)
// listener first must be harmless, and the keys are registered again.
TEST_F(NcpaModule, ReloadingTwiceIsSafe) {
  core().set_setting("certificate", "");

  ASSERT_TRUE(load(NSCAPI::reloadStart));
  ASSERT_TRUE(load(NSCAPI::reloadStart));
  EXPECT_TRUE(module_.unloadModule());
  EXPECT_TRUE(module_.unloadModule()) << "unload is idempotent";
}

TEST_F(NcpaModule, PrepareShutdownWithoutAListenerIsSafe) {
  ASSERT_TRUE(load());
  module_.prepareShutdown();
  EXPECT_TRUE(module_.unloadModule());
}

// ============================================================================
// `nscp ncpa token`
// ============================================================================

TEST_F(NcpaModule, TokenSetStoresAHashNotTheToken) {
  ASSERT_TRUE(load());

  bool handled = false;
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "s3cret"}, &handled);

  EXPECT_TRUE(handled);
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  ASSERT_TRUE(core().was_updated("token"));
  const std::string stored = core().updated_value("token");
  EXPECT_EQ(stored.rfind("pbkdf2-sha256$", 0), 0u) << stored;
  EXPECT_EQ(stored.find("s3cret"), std::string::npos);
  EXPECT_FALSE(core().was_updated("backup token"));
  EXPECT_NE(r.message().find("stored hashed"), std::string::npos) << r.message();
  EXPECT_EQ(core().updated_settings().front().path, kRoot);
}

TEST_F(NcpaModule, TokenSetBackupWritesTheBackupToken) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "s3cret", "--backup"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_TRUE(core().was_updated("backup token"));
  EXPECT_FALSE(core().was_updated("token"));
  EXPECT_NE(r.message().find("The backup token under /settings/NCPA/server has been updated"), std::string::npos) << r.message();
}

// A hash copied from another agent is stored as it is, not hashed again.
TEST_F(NcpaModule, TokenSetKeepsAnAlreadyHashedValue) {
  ASSERT_TRUE(load());

  cli({"token", "--set", kHashed});
  EXPECT_EQ(core().updated_value("token"), kHashed);
}

TEST_F(NcpaModule, TokenWithoutSetPrintsUsageAndWritesNothing) {
  ASSERT_TRUE(load());

  bool handled = false;
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token"}, &handled);

  EXPECT_TRUE(handled);
  EXPECT_NE(r.result(), PB::Common::ResultCode::OK);
  EXPECT_NE(r.message().find("Set the token"), std::string::npos) << r.message();
  EXPECT_TRUE(core().updated_settings().empty());
}

TEST_F(NcpaModule, TokenHelpIsAGoodResponse) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--help"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_NE(r.message().find("Set `backup token` instead of `token`"), std::string::npos) << r.message();
  EXPECT_TRUE(core().updated_settings().empty());
}

// ============================================================================
// `nscp ncpa install`
// ============================================================================

const char *const kSystem = "CheckSystem";
#ifdef WIN32
const char *const kFacts = "/settings/system/windows/facts";
#else
const char *const kFacts = "/settings/system/unix/facts";
#endif

bool wrote(nscapi::test_helpers::stub_core &core, const std::string &path, const std::string &key, const std::string &value) {
  for (const auto &u : core.updated_settings()) {
    if (u.path == path && u.key == key && u.default_value == value) return true;
  }
  return false;
}

// The built-in tree is answered by the system module's and the users
// module's checks and by the `os` facts, so install enables both modules and
// switches the facts on.
TEST_F(NcpaModule, InstallEnablesTheModulesAndTheFactsTheTreeReads) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_TRUE(wrote(core(), "/modules", "NCPAServer", "enabled"));
  EXPECT_TRUE(wrote(core(), "/modules", kSystem, "enabled"));
  EXPECT_TRUE(wrote(core(), "/modules", "CheckSecurity", "enabled"));
  EXPECT_TRUE(wrote(core(), "/modules", "CheckDisk", "enabled"));
  EXPECT_TRUE(wrote(core(), kFacts, "os", "true"));
#ifdef WIN32
  // The collector samples the processes' CPU use only when told to.
  EXPECT_TRUE(wrote(core(), "/settings/system/windows", "process cpu", "true"));
#endif
  // Nothing it was not asked for.
  EXPECT_FALSE(core().was_updated("token"));
  EXPECT_FALSE(core().was_updated("allowed hosts"));
  EXPECT_FALSE(core().was_updated("port"));
  EXPECT_FALSE(core().was_updated("default units"));
  EXPECT_NE(r.message().find("No token given"), std::string::npos) << r.message();
}

TEST_F(NcpaModule, InstallStoresTheTokenHashedAndTheRestAsGiven) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r =
      cli({"install", "--token", "s3cret", "--allowed-hosts", "10.0.0.5", "--port", "5700", "--default-units", "G"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  const std::string stored = core().updated_value("token");
  EXPECT_EQ(stored.rfind("pbkdf2-sha256$", 0), 0u) << stored;
  EXPECT_EQ(r.message().find("s3cret"), std::string::npos) << r.message();
  EXPECT_TRUE(wrote(core(), "/settings/default", "allowed hosts", "10.0.0.5"));
  EXPECT_TRUE(wrote(core(), kRoot, "port", "5700"));
  EXPECT_TRUE(wrote(core(), kRoot, "default units", "G"));
}

TEST_F(NcpaModule, InstallHelpWritesNothing) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--help"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_NE(r.message().find("allowed-hosts"), std::string::npos) << r.message();
  EXPECT_TRUE(core().updated_settings().empty());
}

// The value written for a key under one path, or "" if it was never written.
std::string written(nscapi::test_helpers::stub_core &core, const std::string &path, const std::string &key) {
  for (const auto &u : core.updated_settings()) {
    if (u.path == path && u.key == key) return u.default_value;
  }
  return std::string();
}

const char *const kRoles = "/settings/WEB/server/roles";
const char *const kXiUser = "/settings/WEB/server/users/nagiosxi";

TEST_F(NcpaModule, InstallWithAWebUserLetsItLogInWithTheToken) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_TRUE(wrote(core(), "/modules", "WEBServer", "enabled"));
  // The very hash the token got, so the one secret opens both.
  const std::string token = written(core(), kRoot, "token");
  EXPECT_EQ(token.rfind("pbkdf2-sha256$", 0), 0u) << token;
  EXPECT_EQ(written(core(), kXiUser, "password"), token);
  EXPECT_EQ(written(core(), kXiUser, "role"), "nagiosxi");
  EXPECT_EQ(r.message().find("s3cret"), std::string::npos) << r.message();
  EXPECT_NE(r.message().find("8443"), std::string::npos) << r.message();
}

// By default the role reads and runs checks the way the token already may
// over NCPA - without arguments - and can change nothing.
TEST_F(NcpaModule, AWebUserReadsAndRunsChecksWithoutArgumentsByDefault) {
  ASSERT_TRUE(load());

  cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});

  const std::string grants = written(core(), kRoles, "nagiosxi");
  const std::list<std::string> list = str::utils::split_lst(grants, ",");
  const auto has = [&list](const std::string &g) { return std::find(list.begin(), list.end(), g) != list.end(); };
  for (const char *g : {"info.get", "modules.list", "settings.get", "logs.list", "queries.list", "queries.execute.noargs"}) {
    EXPECT_TRUE(has(g)) << g << " missing from " << grants;
  }
  // discovery.run is an administrator's grant: only the built-in `full` role holds it.
  for (const char *g : {"queries.execute", "modules.load", "modules.enable", "settings.save", "settings.put", "settings.delete", "discovery.run", "*"}) {
    EXPECT_FALSE(has(g)) << g << " in " << grants;
  }
}

TEST_F(NcpaModule, AllowingChangesAddsModulesAndSavingButNeverSettingsPut) {
  ASSERT_TRUE(load());

  cli({"install", "--token", "s3cret", "--web-user", "nagiosxi", "--web-allow-changes"});

  const std::string grants = written(core(), kRoles, "nagiosxi");
  const std::list<std::string> list = str::utils::split_lst(grants, ",");
  const auto has = [&list](const std::string &g) { return std::find(list.begin(), list.end(), g) != list.end(); };
  const std::list<std::string> changes = {"queries.execute", "modules", "modules.load", "modules.unload",
                                          "modules.enable", "modules.disable", "settings.save", "discovery.run"};
  for (const std::string &g : changes) {
    EXPECT_TRUE(has(g)) << g << " missing from " << grants;
  }
  EXPECT_FALSE(has("settings.put")) << grants;
  EXPECT_FALSE(has("settings.delete")) << grants;
}

// A later run adds the user to an agent whose token is already set.
TEST_F(NcpaModule, AWebUserAddedLaterTakesTheTokenAlreadySet) {
  core().set_setting(kRoot, "token", kHashed);
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--web-user", "nagiosxi"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_EQ(written(core(), kXiUser, "password"), kHashed);
  EXPECT_FALSE(core().was_updated("token"));
}

TEST_F(NcpaModule, AWebUserWithoutAnyTokenIsRefused) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--web-user", "nagiosxi"});

  EXPECT_NE(r.result(), PB::Common::ResultCode::OK);
  EXPECT_NE(r.message().find("--token"), std::string::npos) << r.message();
  EXPECT_TRUE(core().updated_settings().empty());
}

TEST_F(NcpaModule, BadWebUserOptionsAreRefusedAndWriteNothing) {
  ASSERT_TRUE(load());

  for (const std::vector<std::string> &args : std::vector<std::vector<std::string>>{
           {"install", "--token", "s3cret", "--web-allow-changes"},
           {"install", "--token", "s3cret", "--web-user", "../roles"},
           {"install", "--token", "s3cret", "--web-user", "a b"},
           // Names WEBServer uses itself: the role would be rewritten for everyone holding it.
           {"install", "--token", "s3cret", "--web-user", "full"},
           {"install", "--token", "s3cret", "--web-user", "Admin"},
           // An empty token would be hashed and stored, for a user nobody can log in as.
           {"install", "--token", "", "--web-user", "nagiosxi"},
           {"install", "--token", ""},
           // No such web user: nothing to move along.
           {"token", "--set", "s3cret", "--web-user", "nagosxi"},
           {"token", "--set", "s3cret", "--web-user", "nagiosxi", "--backup"},
       }) {
    const PB::Commands::ExecuteResponseMessage::Response r = cli(args);
    EXPECT_NE(r.result(), PB::Common::ResultCode::OK) << args.back();
  }
  EXPECT_TRUE(core().updated_settings().empty());
}

// Rotating the token moves the web user along, so the monitoring server keeps
// using the one secret.
TEST_F(NcpaModule, SettingTheTokenCanMoveTheWebUserAlong) {
  core().set_setting(kXiUser, "role", "nagiosxi");
  core().set_setting(kXiUser, "password", "an-earlier-password");
  // The grants install writes, in an order of their own.
  core().set_setting(kRoles, "nagiosxi",
                     "login.get, public,info.get,info.get.version,modules.list,modules.get,settings.get,logs.list,queries.list,queries.get,"
                     "queries.execute.noargs,aliases.list");
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "n3w", "--web-user", "nagiosxi"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  const std::string token = written(core(), kRoot, "token");
  EXPECT_EQ(token.rfind("pbkdf2-sha256$", 0), 0u) << token;
  EXPECT_EQ(written(core(), kXiUser, "password"), token);
  EXPECT_FALSE(core().was_updated("role"));
}

// A user or role of that name that this command did not write is left alone.
TEST_F(NcpaModule, AWebUserNameAlreadyTakenIsRefused) {
  core().set_setting("/settings/WEB/server/users/operator", "role", "full");
  core().set_setting("/settings/WEB/server/users/operator", "password", kHashed);
  core().set_setting(kRoles, "readers", "public,login.get");
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response user = cli({"install", "--token", "s3cret", "--web-user", "operator"});
  EXPECT_NE(user.result(), PB::Common::ResultCode::OK);
  EXPECT_NE(user.message().find("operator"), std::string::npos) << user.message();

  const PB::Commands::ExecuteResponseMessage::Response role = cli({"install", "--token", "s3cret", "--web-user", "readers"});
  EXPECT_NE(role.result(), PB::Common::ResultCode::OK);

  EXPECT_TRUE(core().updated_settings().empty());
}

// A role of the user's own name is not proof that this command wrote the
// pair: a hand-made one has a password and grants of its own.
TEST_F(NcpaModule, AHandMadeWebUserWithARoleOfItsOwnNameIsRefused) {
  const char *const kBackup = "/settings/WEB/server/users/backup";
  core().set_setting(kRoot, "token", kHashed);
  core().set_setting(kBackup, "role", "backup");
  core().set_setting(kBackup, "password", std::string(kHashed) + "00");
  core().set_setting(kRoles, "backup", "public,login.get,scripts.*");
  ASSERT_TRUE(load());

  for (const std::vector<std::string> &args : std::vector<std::vector<std::string>>{
           {"install", "--web-user", "backup"},
           {"install", "--token", "s3cret", "--web-user", "backup"},
           {"token", "--set", "n3w", "--web-user", "backup"},
       }) {
    const PB::Commands::ExecuteResponseMessage::Response r = cli(args);
    EXPECT_NE(r.result(), PB::Common::ResultCode::OK) << args[1];
    EXPECT_NE(r.message().find("backup"), std::string::npos) << r.message();
  }
  EXPECT_TRUE(core().updated_settings().empty());
}

// Whatever its role was changed to, a user the token already opens may follow it.
TEST_F(NcpaModule, AWebUserThatHasTheTokenMayBeNamedWhateverItsGrants) {
  core().set_setting(kRoot, "token", kHashed);
  core().set_setting(kRoot, "backup token", std::string(kHashed) + "00");
  core().set_setting(kXiUser, "role", "nagiosxi");
  core().set_setting(kRoles, "nagiosxi", "public,login.get,metrics.list");
  ASSERT_TRUE(load());

  for (const std::string &password : {std::string(kHashed), std::string(kHashed) + "00"}) {
    core().set_setting(kXiUser, "password", password);
    const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "n3w", "--web-user", "nagiosxi"});
    EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  }
  EXPECT_EQ(written(core(), kXiUser, "password").rfind("pbkdf2-sha256$", 0), 0u);
}

const char *const kWeb = "/settings/WEB/server";
const char *const kDisableAdmin = "disable admin user";

// Enabling WEBServer would add `admin`, with the password all servers share.
TEST_F(NcpaModule, AWebUserDoesNotBringTheAdministratorAlong) {
  for (const char *before : {"", "disabled"}) {
    if (*before != 0) core().set_setting("/modules", "WEBServer", before);
    ASSERT_TRUE(load());
    const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
    EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
    EXPECT_TRUE(wrote(core(), kWeb, kDisableAdmin, "true"));
    EXPECT_NE(r.message().find(kDisableAdmin), std::string::npos) << r.message();
    // Without --only-web the hint would change the password check_nt uses too.
    // And until it has a password of its own, admin has the shared one.
    EXPECT_NE(r.message().find("--only-web` first, then set that to false"), std::string::npos) << r.message();
  }
}

// Users added while WEBServer was in use come back with it, so they are named.
TEST_F(NcpaModule, OtherWebUsersThatComeBackAreWarnedAbout) {
  core().set_sections("/settings/WEB/server/users", {"admin", "nagiosxi", "operator", "norole", "nopassword"});
  core().set_setting("/settings/WEB/server/users/operator", "role", "full");
  core().set_setting("/settings/WEB/server/users/operator", "password", kHashed);
  core().set_setting("/settings/WEB/server/users/norole", "password", kHashed);
  core().set_setting("/settings/WEB/server/users/nopassword", "role", "client");
  ASSERT_TRUE(load());
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_NE(r.message().find("can now log in too: 'operator' (role 'full'), 'norole' (no role). Remove"), std::string::npos) << r.message();
  EXPECT_EQ(r.message().find("nopassword"), std::string::npos) << r.message();
}

// They could log in already where WEBServer was in use.
TEST_F(NcpaModule, OtherWebUsersOfAWebServerInUseAreNotWarnedAbout) {
  core().set_setting("/modules", "WEBServer", "enabled");
  core().set_sections("/settings/WEB/server/users", {"operator"});
  core().set_setting("/settings/WEB/server/users/operator", "role", "full");
  core().set_setting("/settings/WEB/server/users/operator", "password", kHashed);
  ASSERT_TRUE(load());
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_EQ(r.message().find("operator"), std::string::npos) << r.message();
}

TEST_F(NcpaModule, AWebServerInUseKeepsItsAdministrator) {
  for (const char *before : {"enabled", "1", "true"}) {
    core().set_setting("/modules", "WEBServer", before);
    ASSERT_TRUE(load());
    const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
    EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
    EXPECT_FALSE(core().was_updated(kDisableAdmin)) << before;
    EXPECT_EQ(r.message().find("admin"), std::string::npos) << r.message();
  }
}

// `enabled = WEBServer` is the same as `WEBServer = enabled`, whatever the case:
// the core finds the module file regardless of it.
TEST_F(NcpaModule, AWebServerEnabledInReverseKeepsItsAdministrator) {
  for (const char *module : {"WEBServer", "WEBServer.dll", "webserver", "WebServer.dll"}) {
    core().set_keys("/modules", {{"enabled", module}});
    ASSERT_TRUE(load());
    const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
    EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
    EXPECT_FALSE(core().was_updated(kDisableAdmin)) << module;
    EXPECT_EQ(r.message().find("admin"), std::string::npos) << r.message();
  }
}

// Under an alias WEBServer has its settings elsewhere, and enabling it by name
// as well would start a second one on the same port.
TEST_F(NcpaModule, AWebServerUnderAnAliasIsRefused) {
  for (const char *module : {"WEBServer", "WEBServer.dll", "webserver"}) {
    core().set_keys("/modules", {{"web", module}});
    ASSERT_TRUE(load());
    const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
    EXPECT_NE(r.result(), PB::Common::ResultCode::OK) << module;
    EXPECT_NE(r.message().find("/settings/WEB/web/users"), std::string::npos) << r.message();
  }
  EXPECT_TRUE(core().updated_settings().empty());
  // Without --web-user the install has nothing to do with it.
  EXPECT_EQ(cli({"install", "--token", "s3cret"}).result(), PB::Common::ResultCode::OK);
}

TEST_F(NcpaModule, AWebServerUnderAnAliasBesideTheUsualOneIsNotInTheWay) {
  core().set_keys("/modules", {{"web", "WEBServer"}, {"WEBServer", "enabled"}});
  ASSERT_TRUE(load());
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_TRUE(wrote(core(), kXiUser, "role", "nagiosxi"));
  EXPECT_FALSE(core().was_updated(kDisableAdmin));
}

// `WEBServer = web` asks the core for a module named `web`: WEBServer is off.
TEST_F(NcpaModule, AnotherModuleAliasedWebServerIsNotAWebServerInUse) {
  core().set_keys("/modules", {{"WEBServer", "web"}});
  ASSERT_TRUE(load());
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_TRUE(wrote(core(), kWeb, kDisableAdmin, "true"));
}

// One that somebody set up is theirs to keep, but not to bring back unseen.
TEST_F(NcpaModule, AnAdministratorSetUpBeforeIsWarnedAbout) {
  core().set_setting("/settings/WEB/server/users/admin", "role", "full");
  core().set_setting("/settings/WEB/server/users/admin", "password", kHashed);
  ASSERT_TRUE(load());
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_FALSE(core().was_updated(kDisableAdmin));
  EXPECT_NE(r.message().find("WARNING"), std::string::npos) << r.message();
}

TEST_F(NcpaModule, AnAdministratorAllowedOnPurposeIsWarnedAbout) {
  core().set_setting(kWeb, kDisableAdmin, "false");
  ASSERT_TRUE(load());
  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "s3cret", "--web-user", "nagiosxi"});
  EXPECT_FALSE(core().was_updated(kDisableAdmin));
  EXPECT_NE(r.message().find("WARNING"), std::string::npos) << r.message();
}

// `token --web-user` replaces a password, so it is held to the users
// `install --web-user` adds: never the administrator or a user with another role.
TEST_F(NcpaModule, TheTokenIsNotMadeThePasswordOfAnyOtherWebUser) {
  core().set_setting("/settings/WEB/server/users/admin", "role", "full");
  core().set_setting("/settings/WEB/server/users/admin", "password", kHashed);
  core().set_setting("/settings/WEB/server/users/operator", "role", "full");
  core().set_setting("/settings/WEB/server/users/operator", "password", kHashed);
  ASSERT_TRUE(load());

  for (const char *name : {"admin", "operator", "full"}) {
    const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "n3w", "--web-user", name});
    EXPECT_NE(r.result(), PB::Common::ResultCode::OK) << name;
  }
  EXPECT_TRUE(core().updated_settings().empty());
}

// The pair this command wrote - a user whose role has its own name and whose
// password is the token - is its own to update, which is how the level is changed.
TEST_F(NcpaModule, InstallingTheSameWebUserAgainUpdatesIt) {
  core().set_setting(kRoot, "token", kHashed);
  core().set_setting(kXiUser, "role", "nagiosxi");
  core().set_setting(kXiUser, "password", kHashed);
  core().set_setting(kRoles, "nagiosxi", "public,login.get");
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--web-user", "nagiosxi", "--web-allow-changes"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_NE(written(core(), kRoles, "nagiosxi").find("settings.save"), std::string::npos);
}

// A rotation that does not name the web user still moves it: otherwise the
// old token would go on opening the REST API.
TEST_F(NcpaModule, AWebUserThatLogsInWithTheTokenFollowsARotation) {
  const char *const kOther = "/settings/WEB/server/users/operator";
  core().set_setting(kRoot, "token", kHashed);
  core().set_setting(kXiUser, "role", "nagiosxi");
  core().set_setting(kXiUser, "password", kHashed);
  core().set_setting(kOther, "role", "full");
  // A password of its own, not the token.
  core().set_setting(kOther, "password", std::string(kHashed) + "00");
  core().set_sections("/settings/WEB/server/users", {"nagiosxi", "operator"});
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "n3w"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  const std::string token = written(core(), kRoot, "token");
  EXPECT_NE(token, kHashed);
  EXPECT_EQ(written(core(), kXiUser, "password"), token);
  EXPECT_NE(r.message().find("nagiosxi"), std::string::npos) << r.message();
  // A user with a password of its own is not the token's to move.
  EXPECT_EQ(written(core(), kOther, "password"), "");
}

TEST_F(NcpaModule, AWebUserFollowsATokenSetByInstallToo) {
  core().set_setting(kRoot, "token", kHashed);
  core().set_setting(kXiUser, "role", "nagiosxi");
  core().set_setting(kXiUser, "password", kHashed);
  core().set_sections("/settings/WEB/server/users", {"nagiosxi"});
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"install", "--token", "n3w"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_EQ(written(core(), kXiUser, "password"), written(core(), kRoot, "token"));
}

// The backup token is nobody's password, so setting it moves nobody.
TEST_F(NcpaModule, SettingTheBackupTokenLeavesWebUsersAlone) {
  core().set_setting(kRoot, "token", kHashed);
  core().set_setting(kXiUser, "role", "nagiosxi");
  core().set_setting(kXiUser, "password", kHashed);
  core().set_sections("/settings/WEB/server/users", {"nagiosxi"});
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = cli({"token", "--set", "n3w", "--backup"});

  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_EQ(written(core(), kXiUser, "password"), "");
}

// ============================================================================
// The built-in tree's settings
// ============================================================================

TEST_F(NcpaModule, TheTreeKeysDefaultToWhatAStockNcpaAgentDoes) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for(kRoot, "default units"), "Gi");
  EXPECT_EQ(core().default_for(kRoot, "expose version"), "true");
}
