// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "self_update.hpp"

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <file_helpers.hpp>
#include <map>
#include <onboarding/sync.hpp>
#include <string>
#include <vector>

#include "self_updater.hpp"

namespace su = self_update;

namespace {

// --- the rules -------------------------------------------------------------

TEST(SelfUpdateVersion, ParsesTagsAndRunningVersions) {
  EXPECT_EQ("0.28.0", su::parse_version("0.28.0").to_string());
  EXPECT_EQ("0.28.0", su::parse_version("v0.28.0").to_string());
  EXPECT_EQ("0.28.0", su::parse_version("0.28.0-rc1").to_string());
  EXPECT_EQ("0.28.0", su::parse_version("0.28.0 2026-12-01").to_string());
  EXPECT_EQ("0.6.5.12", su::parse_version("0.6.5.12").to_string());
  EXPECT_FALSE(su::parse_version("").valid());
  EXPECT_FALSE(su::parse_version("latest").valid());
  // Not a number that overflows into a small one.
  EXPECT_FALSE(su::parse_version("0.99999999999.1").valid());
}

TEST(SelfUpdateVersion, ComparesNumericallyAndPadsWithZero) {
  const auto v = [](const char *text) { return su::parse_version(text); };
  EXPECT_LT(su::compare(v("0.9.0"), v("0.10.0")), 0);
  EXPECT_GT(su::compare(v("1.0.0"), v("0.99.99")), 0);
  EXPECT_EQ(su::compare(v("0.28"), v("0.28.0")), 0);
  EXPECT_LT(su::compare(v("0.28.0"), v("0.28.0.1")), 0);
}

TEST(SelfUpdateDigest, AcceptsOnlySha256) {
  const std::string hex(64, 'a');
  EXPECT_EQ(hex, su::parse_digest("sha256:" + hex));
  EXPECT_EQ(hex, su::parse_digest("sha256:" + std::string(64, 'A')));
  EXPECT_EQ("", su::parse_digest("sha512:" + hex));
  EXPECT_EQ("", su::parse_digest("sha256:" + hex.substr(1)));
  EXPECT_EQ("", su::parse_digest("sha256:" + std::string(64, 'z')));
  EXPECT_EQ("", su::parse_digest(""));
}

std::string release_json(const std::string &tag, const bool prerelease = false, const bool draft = false, const std::string &assets = "[]") {
  return std::string("{\"tag_name\":\"") + tag + "\",\"prerelease\":" + (prerelease ? "true" : "false") + ",\"draft\":" + (draft ? "true" : "false") +
         ",\"html_url\":\"https://example.com/" + tag + "\",\"assets\":" + assets + "}";
}

std::string asset_json(const std::string &name, const std::string &digest, const std::size_t size) {
  return "{\"name\":\"" + name + "\",\"browser_download_url\":\"https://example.com/dl/" + name + "\",\"digest\":\"" + digest +
         "\",\"size\":" + std::to_string(size) + "}";
}

TEST(SelfUpdateReleases, ReadsOneRelease) {
  su::release rel;
  std::string error;
  const std::string hex(64, 'b');
  ASSERT_TRUE(su::parse_releases(release_json("0.29.0", false, false, "[" + asset_json("NSCP-0.29.0-x64.msi", "sha256:" + hex, 1234) + "]"), false, rel, error))
      << error;
  EXPECT_EQ("0.29.0", rel.tag);
  EXPECT_EQ("0.29.0", rel.number.to_string());
  ASSERT_EQ(1u, rel.assets.size());
  EXPECT_EQ("NSCP-0.29.0-x64.msi", rel.assets[0].name);
  EXPECT_EQ(hex, rel.assets[0].sha256);
  EXPECT_EQ(1234u, rel.assets[0].size);
}

TEST(SelfUpdateReleases, NewestVersionWinsNotTheFirstEntry) {
  // A patch to an old line, published after the newest release.
  const std::string list = "[" + release_json("0.27.5") + "," + release_json("0.28.0") + "," + release_json("0.26.0") + "]";
  su::release rel;
  std::string error;
  ASSERT_TRUE(su::parse_releases(list, false, rel, error)) << error;
  EXPECT_EQ("0.28.0", rel.tag);
}

TEST(SelfUpdateReleases, PreReleasesOnlyWhenAskedForAndDraftsNever) {
  const std::string list = "[" + release_json("0.30.0", false, true) + "," + release_json("0.29.0", true) + "," + release_json("0.28.0") + "]";
  su::release rel;
  std::string error;
  ASSERT_TRUE(su::parse_releases(list, false, rel, error)) << error;
  EXPECT_EQ("0.28.0", rel.tag);
  ASSERT_TRUE(su::parse_releases(list, true, rel, error)) << error;
  EXPECT_EQ("0.29.0", rel.tag);
  EXPECT_TRUE(rel.prerelease);

  EXPECT_FALSE(su::parse_releases(release_json("0.29.0", true), false, rel, error));
  EXPECT_FALSE(su::parse_releases("[]", false, rel, error));
  EXPECT_FALSE(su::parse_releases("not json", false, rel, error));
  EXPECT_FALSE(su::parse_releases("42", false, rel, error));
}

TEST(SelfUpdateReleases, UrlForNewestAndForATag) {
  const std::string api = "https://api.github.com/repos/mickem/nscp/releases";
  EXPECT_EQ(api + "/latest", su::release_url(api, "", false));
  EXPECT_EQ(api, su::release_url(api, "", true));
  EXPECT_EQ(api + "/tags/0.28.0", su::release_url(api, "0.28.0", false));
  // Not the API shape: asked as given.
  EXPECT_EQ("https://mirror.example.com/nscp.json", su::release_url("https://mirror.example.com/nscp.json", "0.28.0", false));

  EXPECT_TRUE(su::valid_tag("0.28.0"));
  EXPECT_TRUE(su::valid_tag("v0.28.0-rc1"));
  EXPECT_FALSE(su::valid_tag(""));
  EXPECT_FALSE(su::valid_tag("../../evil"));
  EXPECT_FALSE(su::valid_tag("0.28.0?x=1"));
}

su::release release_with(const std::vector<std::string> &names) {
  su::release rel;
  rel.tag = "0.29.0";
  rel.number = su::parse_version(rel.tag);
  for (const std::string &name : names) {
    su::asset a;
    a.name = name;
    a.url = "https://example.com/" + name;
    rel.assets.push_back(a);
  }
  return rel;
}

TEST(SelfUpdateInstaller, PicksTheFileOfThisBuildOnly) {
  const su::release rel = release_with(
      {"NSCP-0.29.0-x64.msi", "NSCP-0.29.0-Win32.msi", "NSCP-0.29.0-Win32-legacy-xp.msi", "NSCP-0.29.0-x64.zip", "NSCP-0.29.0-ubuntu-24.04-amd64.deb"});
  su::asset a;
  std::string error;
  ASSERT_TRUE(su::select_installer(rel, "Win32", a, error)) << error;
  EXPECT_EQ("NSCP-0.29.0-Win32.msi", a.name);
  ASSERT_TRUE(su::select_installer(rel, "Win32-legacy-xp", a, error)) << error;
  EXPECT_EQ("NSCP-0.29.0-Win32-legacy-xp.msi", a.name);
  ASSERT_TRUE(su::select_installer(rel, "x64", a, error)) << error;
  EXPECT_EQ("NSCP-0.29.0-x64.msi", a.name);

  EXPECT_FALSE(su::select_installer(rel, "ARM64", a, error));
  EXPECT_NE(std::string::npos, error.find("NSCP-0.29.0-ARM64.msi"));
  // A Linux build has no installer, whatever the release holds.
  EXPECT_FALSE(su::select_installer(rel, "amd64", a, error));
  // Two files answering to one name is not a choice to make.
  EXPECT_FALSE(su::select_installer(release_with({"NSCP-0.29.0-x64.msi", "NSCP-0.29.0-x64.msi"}), "x64", a, error));
}

TEST(SelfUpdateDecision, OnlyNewerUnlessForced) {
  const auto v = [](const char *text) { return su::parse_version(text); };
  EXPECT_TRUE(su::decide(v("0.28.0"), v("0.29.0"), false).install);
  EXPECT_FALSE(su::decide(v("0.28.0"), v("0.28.0"), false).install);
  EXPECT_FALSE(su::decide(v("0.28.0"), v("0.27.0"), false).install);
  EXPECT_TRUE(su::decide(v("0.28.0"), v("0.28.0"), true).install);
  EXPECT_TRUE(su::decide(v("0.28.0"), v("0.27.0"), true).install);
  EXPECT_NE(std::string::npos, su::decide(v("0.28.0"), v("0.27.0"), true).reason.find("downgrading"));
}

TEST(SelfUpdateUrls, PlaintextTakesTheOptIn) {
  std::string error;
  EXPECT_TRUE(su::allowed_url("https://api.github.com/x", false, error));
  EXPECT_FALSE(su::allowed_url("http://mirror/x", false, error));
  EXPECT_NE(std::string::npos, error.find("allow plaintext"));
  EXPECT_TRUE(su::allowed_url("http://mirror/x", true, error));
  EXPECT_FALSE(su::allowed_url("file:///etc/passwd", true, error));
  EXPECT_FALSE(su::allowed_url("", true, error));
}

TEST(SelfUpdateUrls, RedirectsAreAbsoluteOrOnTheSameHost) {
  EXPECT_EQ("https://cdn.example.com/a?b=c", su::resolve_redirect("https://github.com/x/y", "https://cdn.example.com/a?b=c"));
  EXPECT_EQ("https://github.com/other", su::resolve_redirect("https://github.com/x/y", "/other"));
  EXPECT_EQ("https://github.com/other", su::resolve_redirect("https://github.com", "/other"));
  EXPECT_EQ("", su::resolve_redirect("https://github.com/x/y", "//evil.example.com/a"));
  EXPECT_EQ("", su::resolve_redirect("https://github.com/x/y", "relative"));
  EXPECT_EQ("", su::resolve_redirect("https://github.com/x/y", ""));
}

TEST(SelfUpdateWindow, ParsesAndWrapsPastMidnight) {
  su::window w;
  std::string error;
  ASSERT_TRUE(su::parse_window("", w, error));
  EXPECT_TRUE(w.contains(0));
  EXPECT_TRUE(w.contains(12 * 60));

  ASSERT_TRUE(su::parse_window("02:00-04:30", w, error)) << error;
  EXPECT_FALSE(w.contains(119));
  EXPECT_TRUE(w.contains(120));
  EXPECT_TRUE(w.contains(4 * 60 + 29));
  EXPECT_FALSE(w.contains(4 * 60 + 30));

  ASSERT_TRUE(su::parse_window(" 23:00 - 01:00 ", w, error)) << error;
  EXPECT_TRUE(w.contains(23 * 60 + 30));
  EXPECT_TRUE(w.contains(30));
  EXPECT_FALSE(w.contains(60));
  EXPECT_FALSE(w.contains(12 * 60));

  for (const char *bad : {"2-4", "02:00", "24:00-01:00", "02:60-03:00", "02:00-02:00", "night"}) {
    EXPECT_FALSE(su::parse_window(bad, w, error)) << bad;
  }
}

TEST(SelfUpdateAttempt, RoundTripsAndAssesses) {
  su::attempt a;
  a.from = "0.28.0";
  a.target = "0.29.0";
  a.started = 1000;
  a.log = "C:\\ProgramData\\NSClient++\\cache\\update\\install-0.29.0.log";
  a.reported = true;
  const su::attempt b = su::attempt_from_json(su::to_json(a));
  EXPECT_EQ(a.from, b.from);
  EXPECT_EQ(a.target, b.target);
  EXPECT_EQ(a.started, b.started);
  EXPECT_EQ(a.log, b.log);
  EXPECT_TRUE(b.reported);

  EXPECT_EQ(su::outcome::succeeded, su::assess(a, su::parse_version("0.29.0")));
  EXPECT_EQ(su::outcome::failed, su::assess(a, su::parse_version("0.28.0")));
  EXPECT_EQ(su::outcome::none, su::assess(su::attempt(), su::parse_version("0.28.0")));
  EXPECT_EQ(su::outcome::none, su::assess(su::attempt_from_json("garbage"), su::parse_version("0.28.0")));
}

TEST(SelfUpdateAttempt, AFailedVersionIsHeldBackUntilTheRetryInterval) {
  su::attempt a;
  a.from = "0.28.0";
  a.target = "0.29.0";
  a.started = 1000;
  const auto v = [](const char *text) { return su::parse_version(text); };
  EXPECT_TRUE(su::held_back(a, v("0.28.0"), v("0.29.0"), 1000 + 3600, 7 * 86400));
  EXPECT_FALSE(su::held_back(a, v("0.28.0"), v("0.29.0"), 1000 + 7 * 86400, 7 * 86400));
  // A newer release is not the one that failed.
  EXPECT_FALSE(su::held_back(a, v("0.28.0"), v("0.29.1"), 1000 + 3600, 7 * 86400));
  // It took: nothing is held back.
  EXPECT_FALSE(su::held_back(a, v("0.29.0"), v("0.29.0"), 1000 + 3600, 7 * 86400));
  // A clock set back does not hold a release for good.
  EXPECT_FALSE(su::held_back(a, v("0.28.0"), v("0.29.0"), 500, 7 * 86400));
  EXPECT_FALSE(su::held_back(su::attempt(), v("0.28.0"), v("0.29.0"), 2000, 7 * 86400));
}

TEST(SelfUpdateInstaller, ArgumentsAreQuietWithALog) {
  const std::vector<std::string> args = su::installer_arguments("C:\\u\\NSCP.msi", "C:\\u\\install.log");
  const std::vector<std::string> expected = {"/i", "C:\\u\\NSCP.msi", "/qn", "/norestart", "/l*v", "C:\\u\\install.log"};
  EXPECT_EQ(expected, args);
}

// --- settings ----------------------------------------------------------------

struct settings_fixture {
  std::map<std::string, std::string> values;
  std::map<std::string, std::string> defaults;
  std::vector<std::string> errors;

  su::config read() {
    errors.clear();
    return su::read(
        [this](const char *key, const char *type, const char *title, const char *description, const char *fallback) {
          EXPECT_STRNE(title, "") << key;
          EXPECT_STRNE(description, "") << key;
          EXPECT_TRUE(std::string(type) == "string" || std::string(type) == "bool") << key;
          defaults[key] = fallback;
          const auto it = values.find(key);
          return it == values.end() ? std::string(fallback) : it->second;
        },
        errors);
  }
};

TEST(SelfUpdateSettings, DefaultsAreOffStableAndStrict) {
  settings_fixture f;
  const su::config c = f.read();
  EXPECT_TRUE(f.errors.empty());
  EXPECT_FALSE(c.automatic);
  EXPECT_FALSE(c.experimental);
  EXPECT_TRUE(c.require_signature);
  EXPECT_TRUE(c.when.always);
  EXPECT_EQ(std::string(su::default_url), c.url);
  EXPECT_EQ(86400u, c.check_interval);
  EXPECT_EQ(7u * 86400u, c.retry_interval);
  EXPECT_EQ(60u, c.timeout_seconds);
  EXPECT_EQ("peer", c.verify_mode);
  EXPECT_EQ("false", f.defaults["automatic"]);
}

TEST(SelfUpdateSettings, ReadsWhatIsSet) {
  settings_fixture f;
  f.values = {{"automatic", "true"},    {"channel", "experimental"}, {"window", "02:00-04:00"},     {"check interval", "6h"},
              {"retry interval", "2d"}, {"timeout", "10s"},          {"require signature", "false"}};
  const su::config c = f.read();
  EXPECT_TRUE(f.errors.empty());
  EXPECT_TRUE(c.automatic);
  EXPECT_TRUE(c.experimental);
  EXPECT_FALSE(c.when.always);
  EXPECT_EQ(120, c.when.from);
  EXPECT_EQ(6u * 3600u, c.check_interval);
  EXPECT_EQ(2u * 86400u, c.retry_interval);
  EXPECT_EQ(10u, c.timeout_seconds);
  EXPECT_FALSE(c.require_signature);
}

TEST(SelfUpdateSettings, ABadWindowTurnsAutomaticOffRatherThanMeaningAnyTime) {
  settings_fixture f;
  f.values = {{"automatic", "true"}, {"window", "2am-4am"}};
  const su::config c = f.read();
  EXPECT_FALSE(c.automatic);
  ASSERT_EQ(1u, f.errors.size());
  EXPECT_NE(std::string::npos, f.errors[0].find("window"));
}

TEST(SelfUpdateSettings, BadValuesKeepTheDefaults) {
  settings_fixture f;
  f.values = {{"channel", "nightly"}, {"check interval", "5m"}, {"retry interval", "soon"}};
  const su::config c = f.read();
  EXPECT_EQ(3u, f.errors.size());
  EXPECT_FALSE(c.experimental);
  EXPECT_EQ(86400u, c.check_interval);
  EXPECT_EQ(7u * 86400u, c.retry_interval);
}

// --- the engine, against a scripted server and a scripted platform ----------

class silent_logger : public nsclient::logging::log_interface {
 public:
  std::vector<std::string> infos;
  std::vector<std::string> errors;
  void trace(const std::string &, const char *, int, const std::string &) override {}
  void debug(const std::string &, const char *, int, const std::string &) override {}
  void info(const std::string &, const char *, int, const std::string &message) override { infos.push_back(message); }
  void warning(const std::string &, const char *, int, const std::string &) override {}
  void error(const std::string &, const char *, int, const std::string &message) override { errors.push_back(message); }
  void critical(const std::string &, const char *, int, const std::string &) override {}
  bool should_trace() const override { return false; }
  bool should_debug() const override { return false; }
  bool should_info() const override { return true; }
  bool should_warning() const override { return true; }
  bool should_error() const override { return true; }
  bool should_critical() const override { return true; }
};

class SelfUpdateEngine : public ::testing::Test {
 protected:
  boost::filesystem::path folder_;
  su::config config_;
  su::identity who_;
  su::seams seams_;
  // url -> answer; a url that is not here answers 404.
  std::map<std::string, http::response> server_;
  std::vector<std::string> requested_;
  std::vector<std::vector<std::string> > started_;
  std::shared_ptr<silent_logger> log_ = std::make_shared<silent_logger>();
  nsclient::logging::log_client_accessor logger_;

  const std::string api_ = "https://api.example.com/releases";
  const std::string msi_ = "this is not really an installer";

  void SetUp() override {
    folder_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-self-update-%%%%-%%%%");
    boost::filesystem::create_directories(folder_);
    config_.url = api_;
    config_.folder = folder_.string();
    who_.running = "0.28.0";
    who_.flavour = "x64";
    logger_ = log_;

    seams_.get = [this](const std::string &url, std::size_t max_bytes) {
      requested_.push_back(url);
      const auto it = server_.find(url);
      if (it == server_.end()) return http::response("HTTP/1.1", 404, "Not Found");
      if (it->second.payload_.size() > max_bytes) throw std::runtime_error("body over the limit");
      return it->second;
    };
    seams_.supported = [] { return true; };
    seams_.elevated = [] { return true; };
    seams_.installed_by_msi = [] { return true; };
    seams_.protect_folder = [](const std::string &, std::string &) { return true; };
    seams_.verify_publisher = [](const std::string &, std::string &publisher, std::string &) {
      publisher = "CN=Test Publisher";
      return true;
    };
    seams_.start_installer = [this](const std::vector<std::string> &arguments, std::string &) {
      started_.push_back(arguments);
      return true;
    };
  }
  void TearDown() override {
    boost::system::error_code ec;
    boost::filesystem::remove_all(folder_, ec);
  }

  static http::response ok(const std::string &body) {
    http::response r("HTTP/1.1", 200, "OK");
    r.payload_ = body;
    return r;
  }
  static http::response redirect(const std::string &to) {
    http::response r("HTTP/1.1", 302, "Found");
    r.add_header("Location", to);
    return r;
  }

  // Publish `tag` as the newest release, with the installer served from a
  // second host behind a redirect, the way GitHub does it.
  void publish(const std::string &tag, const std::string &digest = "") {
    const std::string name = "NSCP-" + tag + "-x64.msi";
    const std::string sha = digest.empty() ? onboarding::sha256_hex(msi_) : digest;
    server_[api_ + "/latest"] = ok(release_json(tag, false, false, "[" + asset_json(name, "sha256:" + sha, msi_.size()) + "]"));
    server_[api_ + "/tags/" + tag] = server_[api_ + "/latest"];
    server_["https://example.com/dl/" + name] = redirect("https://cdn.example.com/" + name);
    server_["https://cdn.example.com/" + name] = ok(msi_);
  }

  bool install(std::string &error, su::started &out) {
    su::release rel;
    if (!su::lookup(config_, who_, "", rel, error, seams_)) return false;
    su::asset installer;
    if (!su::select_installer(rel, who_.flavour, installer, error)) return false;
    return su::install(config_, who_, rel, installer, out, error, seams_);
  }
};

TEST_F(SelfUpdateEngine, LooksUpTheNewestAndATag) {
  publish("0.29.0");
  su::release rel;
  std::string error;
  ASSERT_TRUE(su::lookup(config_, who_, "", rel, error, seams_)) << error;
  EXPECT_EQ("0.29.0", rel.tag);
  ASSERT_TRUE(su::lookup(config_, who_, "0.29.0", rel, error, seams_)) << error;
  EXPECT_FALSE(su::lookup(config_, who_, "0.1.0", rel, error, seams_));
  EXPECT_NE(std::string::npos, error.find("no release 0.1.0"));
  EXPECT_FALSE(su::lookup(config_, who_, "../evil", rel, error, seams_));
}

TEST_F(SelfUpdateEngine, ATagAnsweredWithAnotherReleaseIsRefused) {
  publish("0.29.0");
  server_[api_ + "/tags/0.27.0"] = server_[api_ + "/latest"];
  su::release rel;
  std::string error;
  EXPECT_FALSE(su::lookup(config_, who_, "0.27.0", rel, error, seams_));
}

TEST_F(SelfUpdateEngine, PlaintextIsRefusedBeforeAnythingIsAsked) {
  config_.url = "http://mirror.example.com/releases";
  su::release rel;
  std::string error;
  EXPECT_FALSE(su::lookup(config_, who_, "", rel, error, seams_));
  EXPECT_TRUE(requested_.empty());
  EXPECT_NE(std::string::npos, error.find("allow plaintext"));
}

TEST_F(SelfUpdateEngine, InstallsAVerifiedInstaller) {
  publish("0.29.0");
  std::string error;
  su::started out;
  ASSERT_TRUE(install(error, out)) << error;
  EXPECT_EQ("CN=Test Publisher", out.publisher);
  ASSERT_EQ(1u, started_.size());
  EXPECT_EQ(su::installer_arguments(out.file, out.log), started_[0]);
  EXPECT_EQ(msi_, file_helpers::read_file_as_string(out.file));

  const su::attempt a = su::read_attempt(config_.folder);
  EXPECT_EQ("0.28.0", a.from);
  EXPECT_EQ("0.29.0", a.target);
  EXPECT_EQ(out.log, a.log);
  EXPECT_FALSE(a.reported);
}

TEST_F(SelfUpdateEngine, AWrongDigestNeverReachesTheInstaller) {
  publish("0.29.0", std::string(64, '0'));
  std::string error;
  su::started out;
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("does not match the published SHA-256"));
  EXPECT_TRUE(started_.empty());
  EXPECT_FALSE(boost::filesystem::exists(folder_ / "NSCP-0.29.0-x64.msi"));
  EXPECT_FALSE(su::read_attempt(config_.folder).valid());
}

TEST_F(SelfUpdateEngine, NoPublishedDigestIsARefusalNotAPass) {
  server_[api_ + "/latest"] =
      ok(release_json("0.29.0", false, false, "[{\"name\":\"NSCP-0.29.0-x64.msi\",\"browser_download_url\":\"https://example.com/dl/x.msi\"}]"));
  std::string error;
  su::started out;
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("publishes no SHA-256"));
  // Refused before the download.
  EXPECT_EQ(1u, requested_.size());
  EXPECT_TRUE(started_.empty());
}

TEST_F(SelfUpdateEngine, ABadSignatureRemovesTheFileAndStartsNothing) {
  publish("0.29.0");
  seams_.verify_publisher = [](const std::string &, std::string &, std::string &error) {
    error = "the file is not signed";
    return false;
  };
  std::string error;
  su::started out;
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("the file is not signed"));
  EXPECT_TRUE(started_.empty());
  EXPECT_FALSE(boost::filesystem::exists(folder_ / "NSCP-0.29.0-x64.msi"));
}

TEST_F(SelfUpdateEngine, TheSignatureCheckIsSkippedOnlyWhenTurnedOff) {
  publish("0.29.0");
  config_.require_signature = false;
  seams_.verify_publisher = [](const std::string &, std::string &, std::string &) {
    ADD_FAILURE() << "the signature was checked";
    return false;
  };
  std::string error;
  su::started out;
  ASSERT_TRUE(install(error, out)) << error;
  EXPECT_EQ("", out.publisher);
  EXPECT_EQ(1u, started_.size());
}

TEST_F(SelfUpdateEngine, EveryPreconditionStopsBeforeTheDownload) {
  publish("0.29.0");
  std::string error;
  su::started out;

  seams_.supported = [] { return false; };
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("only supported on Windows"));
  seams_.supported = [] { return true; };

  seams_.installed_by_msi = [] { return false; };
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("not installed by the MSI"));
  seams_.installed_by_msi = [] { return true; };

  seams_.elevated = [] { return false; };
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("elevated"));
  seams_.elevated = [] { return true; };

  seams_.protect_folder = [](const std::string &, std::string &e) {
    e = "it is a junction or a link, not a folder";
    return false;
  };
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("junction"));

  EXPECT_TRUE(started_.empty());
  for (const std::string &url : requested_) EXPECT_EQ(api_ + "/latest", url);
}

TEST_F(SelfUpdateEngine, ARedirectFromHttpsToHttpIsRefused) {
  publish("0.29.0");
  config_.allow_plaintext = true;
  server_["https://example.com/dl/NSCP-0.29.0-x64.msi"] = redirect("http://cdn.example.com/NSCP-0.29.0-x64.msi");
  server_["http://cdn.example.com/NSCP-0.29.0-x64.msi"] = ok(msi_);
  std::string error;
  su::started out;
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("redirect from https"));
  EXPECT_TRUE(started_.empty());
}

TEST_F(SelfUpdateEngine, ARedirectLoopEnds) {
  publish("0.29.0");
  server_["https://example.com/dl/NSCP-0.29.0-x64.msi"] = redirect("https://example.com/dl/NSCP-0.29.0-x64.msi");
  std::string error;
  su::started out;
  EXPECT_FALSE(install(error, out));
  EXPECT_NE(std::string::npos, error.find("too many redirects"));
}

TEST_F(SelfUpdateEngine, AnInstallerNameWithAPathInItIsRefused) {
  su::release rel;
  rel.tag = "0.29.0";
  rel.number = su::parse_version(rel.tag);
  su::asset installer;
  installer.name = "..\\..\\Windows\\evil.msi";
  installer.url = "https://example.com/evil.msi";
  installer.sha256 = onboarding::sha256_hex(msi_);
  std::string error;
  su::started out;
  EXPECT_FALSE(su::install(config_, who_, rel, installer, out, error, seams_));
  EXPECT_NE(std::string::npos, error.find("refusing the installer name"));
  EXPECT_TRUE(requested_.empty());
}

TEST_F(SelfUpdateEngine, TheOutcomeIsReportedOnceByWhoeverComesUpNext) {
  publish("0.29.0");
  std::string error;
  su::started out;
  ASSERT_TRUE(install(error, out)) << error;

  // Still 0.28.0: the installer did not take.
  EXPECT_EQ(su::outcome::failed, su::report_previous_attempt(config_, who_, logger_));
  ASSERT_EQ(1u, log_->errors.size());
  EXPECT_NE(std::string::npos, log_->errors[0].find("did not install"));
  EXPECT_NE(std::string::npos, log_->errors[0].find(out.log));
  su::report_previous_attempt(config_, who_, logger_);
  EXPECT_EQ(1u, log_->errors.size());

  // The same record read by the new version: it took, and the installer is
  // cleaned up.
  su::attempt a = su::read_attempt(config_.folder);
  a.reported = false;
  ASSERT_TRUE(su::write_attempt(config_.folder, a));
  who_.running = "0.29.0";
  EXPECT_EQ(su::outcome::succeeded, su::report_previous_attempt(config_, who_, logger_));
  ASSERT_EQ(1u, log_->infos.size());
  EXPECT_NE(std::string::npos, log_->infos[0].find("updated from 0.28.0 to 0.29.0"));
  EXPECT_FALSE(boost::filesystem::exists(out.file));
}

TEST_F(SelfUpdateEngine, TheUpdaterInstallsANewerReleaseInsideTheWindowOnly) {
  publish("0.29.0");
  std::string window_error;
  ASSERT_TRUE(su::parse_window("02:00-04:00", config_.when, window_error));
  su::updater updater(logger_, config_, who_, seams_);

  EXPECT_EQ(su::updater::round::outside_window, updater.check(12 * 60, 1000));
  EXPECT_TRUE(requested_.empty());

  EXPECT_EQ(su::updater::round::done, updater.check(3 * 60, 1000));
  EXPECT_EQ(1u, started_.size());
}

TEST_F(SelfUpdateEngine, TheUpdaterLeavesTheRunningAndOlderVersionsAlone) {
  publish("0.28.0");
  su::updater updater(logger_, config_, who_, seams_);
  EXPECT_EQ(su::updater::round::done, updater.check(0, 1000));
  publish("0.27.0");
  EXPECT_EQ(su::updater::round::done, updater.check(0, 1000));
  EXPECT_TRUE(started_.empty());
  EXPECT_TRUE(log_->errors.empty());
}

TEST_F(SelfUpdateEngine, TheUpdaterDoesNotRetryAFailedInstallOnEveryCheck) {
  publish("0.29.0");
  su::updater updater(logger_, config_, who_, seams_);
  const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
  EXPECT_EQ(su::updater::round::done, updater.check(0, now));
  ASSERT_EQ(1u, started_.size());

  // Still on 0.28.0 an hour and a day later: the installer is not started
  // again, and the reason is logged once.
  EXPECT_EQ(su::updater::round::done, updater.check(0, now + 3600));
  EXPECT_EQ(su::updater::round::done, updater.check(0, now + 86400));
  EXPECT_EQ(1u, started_.size());
  // "did not install" from the outcome report, and one "did not take".
  EXPECT_EQ(2u, log_->errors.size());

  // After the retry interval it is tried again; a newer release at once.
  EXPECT_EQ(su::updater::round::done, updater.check(0, now + 8 * 86400));
  EXPECT_EQ(2u, started_.size());
}

TEST_F(SelfUpdateEngine, TheUpdaterReportsAFailedLookupOnce) {
  su::updater updater(logger_, config_, who_, seams_);
  EXPECT_EQ(su::updater::round::failed, updater.check(0, 1000));
  EXPECT_EQ(su::updater::round::failed, updater.check(0, 2000));
  EXPECT_EQ(1u, log_->errors.size());
}

}  // namespace
