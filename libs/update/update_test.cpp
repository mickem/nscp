// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <algorithm>
#include <bytes/base64.hpp>
#include <memory>
#include <string>
#include <update/update.hpp>
#include <vector>

namespace {

struct evp_pkey_deleter {
  void operator()(EVP_PKEY *p) const { EVP_PKEY_free(p); }
};
struct evp_md_ctx_deleter {
  void operator()(EVP_MD_CTX *p) const { EVP_MD_CTX_free(p); }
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

std::string public_key_pem(EVP_PKEY *key) {
  const std::unique_ptr<BIO, bio_deleter> bio(BIO_new(BIO_s_mem()));
  PEM_write_bio_PUBKEY(bio.get(), key);
  char *data = nullptr;
  const long len = BIO_get_mem_data(bio.get(), &data);
  return std::string(data, static_cast<std::size_t>(len));
}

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

// The way the release workflow signs: over the domain-prefixed bytes.
std::string sign_manifest(EVP_PKEY *key, const std::string &manifest) { return sign_raw(key, self_update::manifest_signing_bytes(manifest)); }

const std::string kSha(64, 'a');

std::string manifest_json(const std::string &version = "0.30.3", const std::string &asset = "NSCP-0.30.3-x64.msi", const std::string &sha = kSha,
                          const std::string &size = "1024", const std::string &schema = "1", const std::string &product = "nsclient++") {
  return "{\"schema\":" + schema + ",\"product\":\"" + product + "\",\"version\":\"" + version + "\",\"assets\":[{\"name\":\"" + asset + "\",\"sha256\":\"" +
         sha + "\",\"size\":" + size + "}]}";
}

self_update::platform linux_host(const std::string &release_text, const std::string &arch = "x64") {
  self_update::platform p;
  p.os = "linux";
  p.arch = arch;
  self_update::apply_os_release(distro_release::parse(release_text), p);
  return p;
}

std::string suffix_for(const self_update::platform &p) {
  std::string suffix, error;
  return self_update::select_asset_suffix(p, suffix, error) ? suffix : "ERROR: " + error;
}

}  // namespace

// --- versions ----------------------------------------------------------------

TEST(UpdateVersion, ParsesTagsAndTheRunningBuildString) {
  self_update::version v;
  ASSERT_TRUE(self_update::parse_version("0.30.2", v));
  EXPECT_EQ(v.to_string(), "0.30.2");
  ASSERT_TRUE(self_update::parse_version("v0.30.2", v));
  EXPECT_EQ(v.to_string(), "0.30.2");
  // CURRENT_SERVICE_VERSION is "<version> <date>".
  ASSERT_TRUE(self_update::parse_version("0.30.2 2026-12-24", v));
  EXPECT_EQ(v.to_string(), "0.30.2");
  ASSERT_TRUE(self_update::parse_version("0.5.2.35", v));
  EXPECT_EQ(v.to_string(), "0.5.2.35");
}

TEST(UpdateVersion, RefusesAnythingThatIsNotDottedNumbers) {
  self_update::version v;
  for (const char *bad : {"", "v", "0.30.x", "0..30", "0.30.", ".30", "0.30.2-rc1", "1.2.3.4.5", "0.30.2;rm", "1234567.0", "latest"}) {
    EXPECT_FALSE(self_update::parse_version(bad, v)) << bad;
  }
}

TEST(UpdateVersion, ComparesNumericallyAndPadsWithZero) {
  self_update::version a, b;
  ASSERT_TRUE(self_update::parse_version("0.9.1", a));
  ASSERT_TRUE(self_update::parse_version("0.10.0", b));
  EXPECT_LT(self_update::compare(a, b), 0);
  EXPECT_GT(self_update::compare(b, a), 0);
  ASSERT_TRUE(self_update::parse_version("0.30", a));
  ASSERT_TRUE(self_update::parse_version("0.30.0", b));
  EXPECT_EQ(self_update::compare(a, b), 0);
  ASSERT_TRUE(self_update::parse_version("0.30.2.1", a));
  ASSERT_TRUE(self_update::parse_version("0.30.2", b));
  EXPECT_GT(self_update::compare(a, b), 0);
}

// --- manifest signature ------------------------------------------------------

TEST(UpdateManifestSignature, AcceptsAManifestSignedByTheReleaseKey) {
  const pkey_ptr key = generate_ed25519();
  const std::string manifest = manifest_json();
  std::string error;
  EXPECT_TRUE(self_update::verify_manifest({public_key_pem(key.get())}, manifest, sign_manifest(key.get(), manifest), error)) << error;
  // The signature file usually ends in a newline.
  EXPECT_TRUE(self_update::verify_manifest({public_key_pem(key.get())}, manifest, sign_manifest(key.get(), manifest) + "\n", error)) << error;
}

TEST(UpdateManifestSignature, RefusesAChangedManifest) {
  const pkey_ptr key = generate_ed25519();
  const std::string manifest = manifest_json();
  const std::string signature = sign_manifest(key.get(), manifest);
  std::string error;
  EXPECT_FALSE(self_update::verify_manifest({public_key_pem(key.get())}, manifest_json("0.30.4", "NSCP-0.30.4-x64.msi"), signature, error));
  EXPECT_FALSE(error.empty());
}

TEST(UpdateManifestSignature, RefusesAnotherKey) {
  const pkey_ptr key = generate_ed25519();
  const pkey_ptr other = generate_ed25519();
  const std::string manifest = manifest_json();
  std::string error;
  EXPECT_FALSE(self_update::verify_manifest({public_key_pem(key.get())}, manifest, sign_manifest(other.get(), manifest), error));
}

// A signature the same key made over the bare manifest bytes - what any other
// use of the key would produce - is not a manifest signature.
TEST(UpdateManifestSignature, RefusesASignatureWithoutTheDomainPrefix) {
  const pkey_ptr key = generate_ed25519();
  const std::string manifest = manifest_json();
  std::string error;
  EXPECT_FALSE(self_update::verify_manifest({public_key_pem(key.get())}, manifest, sign_raw(key.get(), manifest), error));
}

TEST(UpdateManifestSignature, AcceptsAnyOfSeveralKeysForRotation) {
  const pkey_ptr old_key = generate_ed25519();
  const pkey_ptr new_key = generate_ed25519();
  const std::string manifest = manifest_json();
  const std::vector<std::string> keys = {public_key_pem(old_key.get()), public_key_pem(new_key.get())};
  std::string error;
  EXPECT_TRUE(self_update::verify_manifest(keys, manifest, sign_manifest(new_key.get(), manifest), error)) << error;
  EXPECT_TRUE(self_update::verify_manifest(keys, manifest, sign_manifest(old_key.get(), manifest), error)) << error;
}

TEST(UpdateManifestSignature, RefusesWhenThereIsNoKeyOrNoSignature) {
  const pkey_ptr key = generate_ed25519();
  const std::string manifest = manifest_json();
  std::string error;
  EXPECT_FALSE(self_update::verify_manifest({}, manifest, sign_manifest(key.get(), manifest), error));
  EXPECT_NE(error.find("no release public key"), std::string::npos) << error;
  EXPECT_FALSE(self_update::verify_manifest({public_key_pem(key.get())}, manifest, "", error));
  EXPECT_FALSE(self_update::verify_manifest({public_key_pem(key.get())}, manifest, "not base64 !!", error));
  EXPECT_FALSE(self_update::verify_manifest({"not a key"}, manifest, sign_manifest(key.get(), manifest), error));
}

// This build ships without a key until the maintainer adds one; when one is
// added it has to be a key OpenSSL can read, or every update fails.
TEST(UpdateManifestSignature, CompiledInKeysAreUsable) {
  for (const std::string &pem : self_update::release_public_keys()) {
    const std::unique_ptr<BIO, bio_deleter> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    const pkey_ptr key(PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr));
    ASSERT_TRUE(key) << pem;
    EXPECT_EQ(EVP_PKEY_id(key.get()), EVP_PKEY_ED25519) << pem;
  }
}

// --- manifest content --------------------------------------------------------

TEST(UpdateManifest, ParsesAssets) {
  self_update::manifest m;
  std::string error;
  ASSERT_TRUE(self_update::parse_manifest(manifest_json(), m, error)) << error;
  EXPECT_EQ(m.version, "0.30.3");
  ASSERT_EQ(m.assets.size(), 1u);
  const self_update::manifest_asset *asset = m.find("NSCP-0.30.3-x64.msi");
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->sha256, kSha);
  EXPECT_EQ(asset->size, 1024u);
  EXPECT_EQ(m.find("NSCP-0.30.3-Win32.msi"), nullptr);
  EXPECT_EQ(self_update::manifest_file_name("0.30.3"), "NSCP-0.30.3-manifest.json");
}

TEST(UpdateManifest, RefusesWhatItCannotVouchFor) {
  self_update::manifest m;
  std::string error;
  const auto bad = [&m, &error](const std::string &json) { return !self_update::parse_manifest(json, m, error) && !error.empty(); };
  EXPECT_TRUE(bad("not json"));
  EXPECT_TRUE(bad("[]"));
  EXPECT_TRUE(bad("{}"));
  // A newer layout is declined, not misread.
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", kSha, "1024", "2")));
  EXPECT_NE(error.find("schema 2"), std::string::npos) << error;
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", kSha, "1024", "1", "something-else")));
  EXPECT_TRUE(bad(manifest_json("latest")));
  EXPECT_TRUE(bad(manifest_json("v0.30.3")));
  // Digest and size.
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", "abc")));
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", std::string(64, 'A'))));
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", kSha, "0")));
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", kSha, "-5")));
  EXPECT_TRUE(bad(manifest_json("0.30.3", "NSCP-0.30.3-x64.msi", kSha, "\"1024\"")));
}

// The name becomes a path component and an installer argument.
TEST(UpdateManifest, RefusesAssetNamesThatAreNotPlainFileNames) {
  self_update::manifest m;
  std::string error;
  for (const char *name : {"../NSCP-0.30.3-x64.msi", "NSCP-0.30.3-../../x.msi", "NSCP-0.30.3-x64.msi /qb", "NSCP-0.30.3-a/b.msi", "NSCP-0.30.3-a\\\\b.msi",
                           "NSCP-0.30.3-x64.msi;id", "-NSCP-0.30.3-x64.msi", ""}) {
    EXPECT_FALSE(self_update::parse_manifest(manifest_json("0.30.3", name), m, error)) << name;
  }
  // An asset of another version does not belong in this manifest.
  EXPECT_FALSE(self_update::parse_manifest(manifest_json("0.30.3", "NSCP-0.30.2-x64.msi"), m, error));
  EXPECT_FALSE(self_update::parse_manifest(manifest_json("0.30.3", "other-0.30.3-x64.msi"), m, error));
}

TEST(UpdateManifest, RefusesADuplicateAsset) {
  const std::string entry = "{\"name\":\"NSCP-0.30.3-x64.msi\",\"sha256\":\"" + kSha + "\",\"size\":1}";
  const std::string json = "{\"schema\":1,\"product\":\"nsclient++\",\"version\":\"0.30.3\",\"assets\":[" + entry + "," + entry + "]}";
  self_update::manifest m;
  std::string error;
  EXPECT_FALSE(self_update::parse_manifest(json, m, error));
  EXPECT_NE(error.find("twice"), std::string::npos) << error;
}

// --- release listing ---------------------------------------------------------

TEST(UpdateRelease, ReadsASingleRelease) {
  const std::string json =
      "{\"tag_name\":\"0.30.3\",\"draft\":false,\"prerelease\":false,\"assets\":["
      "{\"name\":\"NSCP-0.30.3-x64.msi\",\"browser_download_url\":\"https://example.com/a.msi\"},"
      "{\"name\":\"broken\"}]}";
  self_update::release r;
  std::string error;
  ASSERT_TRUE(self_update::parse_release(json, false, r, error)) << error;
  EXPECT_EQ(r.tag, "0.30.3");
  ASSERT_EQ(r.assets.size(), 1u);
  EXPECT_EQ(r.url_of("NSCP-0.30.3-x64.msi"), "https://example.com/a.msi");
  EXPECT_EQ(r.url_of("missing"), "");
}

TEST(UpdateRelease, SkipsDraftsAndPreReleasesInAList) {
  const std::string json = "[{\"tag_name\":\"0.31.0\",\"draft\":true},{\"tag_name\":\"0.30.9\",\"prerelease\":true},{\"tag_name\":\"0.30.3\"}]";
  self_update::release r;
  std::string error;
  ASSERT_TRUE(self_update::parse_release(json, false, r, error)) << error;
  EXPECT_EQ(r.tag, "0.30.3");
  ASSERT_TRUE(self_update::parse_release(json, true, r, error)) << error;
  EXPECT_EQ(r.tag, "0.30.9");
  EXPECT_TRUE(r.prerelease);
}

TEST(UpdateRelease, ReportsWhyNothingWasPicked) {
  self_update::release r;
  std::string error;
  EXPECT_FALSE(self_update::parse_release("[]", false, r, error));
  EXPECT_EQ(error, "no stable release found");
  EXPECT_FALSE(self_update::parse_release("{\"tag_name\":\"0.31.0\",\"prerelease\":true}", false, r, error));
  EXPECT_NE(error.find("pre-release"), std::string::npos) << error;
  EXPECT_FALSE(self_update::parse_release("<html>", false, r, error));
  EXPECT_FALSE(self_update::parse_release("42", false, r, error));
}

// --- choosing the package ----------------------------------------------------

TEST(UpdateAsset, Windows) {
  self_update::platform p;
  p.os = "windows";
  p.arch = "x64";
  EXPECT_EQ(suffix_for(p), "x64.msi");
  p.arch = "x86";
  EXPECT_EQ(suffix_for(p), "Win32.msi");
  p.arch = "arm64";
  EXPECT_EQ(suffix_for(p), "ARM64.msi");
  p.arch = "x86";
  p.legacy_windows = true;
  EXPECT_EQ(suffix_for(p), "Win32-legacy-xp.msi");
  p.arch = "x64";
  EXPECT_EQ(suffix_for(p).substr(0, 6), "ERROR:");
}

TEST(UpdateAsset, MacOs) {
  self_update::platform p;
  p.os = "macos";
  p.arch = "arm64";
  EXPECT_EQ(suffix_for(p), "macos-arm64.pkg");
  p.arch = "x64";
  EXPECT_EQ(suffix_for(p).substr(0, 6), "ERROR:");
}

TEST(UpdateAsset, Ubuntu) {
  const std::string os_release = "NAME=\"Ubuntu\"\nVERSION_ID=\"24.04\"\nID=ubuntu\nID_LIKE=debian\nVERSION_CODENAME=noble\n";
  EXPECT_EQ(suffix_for(linux_host(os_release)), "ubuntu-24.04-amd64.deb");
  EXPECT_EQ(suffix_for(linux_host(os_release, "arm64")), "ubuntu-24.04-arm64.deb");
  // Another Ubuntu release links against other libraries: no substitute.
  EXPECT_EQ(suffix_for(linux_host("ID=ubuntu\nVERSION_ID=\"22.04\"\nID_LIKE=debian\n")).substr(0, 6), "ERROR:");
}

TEST(UpdateAsset, DebianAndItsRebrands) {
  EXPECT_EQ(suffix_for(linux_host("ID=debian\nVERSION_ID=\"13\"\nVERSION_CODENAME=trixie\n")), "debian-trixie-amd64.deb");
  EXPECT_EQ(suffix_for(linux_host("ID=debian\nVERSION_ID=\"13\"\nVERSION_CODENAME=trixie\n", "arm64")), "debian-trixie-arm64.deb");
  // Raspberry Pi OS 64-bit reports debian; the 32-bit one raspbian.
  EXPECT_EQ(suffix_for(linux_host("ID=raspbian\nID_LIKE=debian\nVERSION_ID=\"13\"\n", "arm64")), "debian-trixie-arm64.deb");
  EXPECT_EQ(suffix_for(linux_host("ID=debian\nVERSION_ID=\"12\"\nVERSION_CODENAME=bookworm\n")).substr(0, 6), "ERROR:");
  // An Ubuntu derivative is not Debian for this purpose, and has no package.
  EXPECT_EQ(suffix_for(linux_host("ID=linuxmint\nID_LIKE=\"ubuntu debian\"\nVERSION_ID=\"22\"\n")).substr(0, 6), "ERROR:");
}

TEST(UpdateAsset, EnterpriseLinux) {
  EXPECT_EQ(suffix_for(linux_host("ID=\"rocky\"\nID_LIKE=\"rhel centos fedora\"\nVERSION_ID=\"9.4\"\n")), "rocky-9-x86_64.rpm");
  EXPECT_EQ(suffix_for(linux_host("ID=\"rhel\"\nVERSION_ID=\"10.0\"\n", "arm64")), "rocky-10-aarch64.rpm");
  EXPECT_EQ(suffix_for(linux_host("ID=\"almalinux\"\nID_LIKE=\"rhel centos fedora\"\nVERSION_ID=\"9.5\"\n")), "rocky-9-x86_64.rpm");
  EXPECT_EQ(suffix_for(linux_host("ID=\"rocky\"\nVERSION_ID=\"8.10\"\n")).substr(0, 6), "ERROR:");
}

TEST(UpdateAsset, UnknownPlatformsAreRefusedWithWhatWasDetected) {
  std::string suffix, error;
  EXPECT_FALSE(self_update::select_asset_suffix(linux_host("ID=arch\n"), suffix, error));
  EXPECT_NE(error.find("arch"), std::string::npos) << error;
  EXPECT_NE(error.find("--asset"), std::string::npos) << error;
  EXPECT_FALSE(self_update::select_asset_suffix(linux_host(""), suffix, error));
  EXPECT_FALSE(self_update::select_asset_suffix(linux_host("ID=ubuntu\nVERSION_ID=24.04\n", "x86"), suffix, error));
  self_update::platform p;
  p.os = "freebsd";
  EXPECT_FALSE(self_update::select_asset_suffix(p, suffix, error));
  EXPECT_EQ(self_update::asset_file_name("0.30.3", "x64.msi"), "NSCP-0.30.3-x64.msi");
}

// --- installing --------------------------------------------------------------

TEST(UpdateInstall, KindByExtension) {
  EXPECT_EQ(self_update::kind_of("NSCP-0.30.3-x64.msi"), self_update::package_kind::msi);
  EXPECT_EQ(self_update::kind_of("NSCP-0.30.3-X64.MSI"), self_update::package_kind::msi);
  EXPECT_EQ(self_update::kind_of("a.deb"), self_update::package_kind::deb);
  EXPECT_EQ(self_update::kind_of("a.rpm"), self_update::package_kind::rpm);
  EXPECT_EQ(self_update::kind_of("a.pkg"), self_update::package_kind::pkg);
  EXPECT_EQ(self_update::kind_of("a.zip"), self_update::package_kind::unknown);
  EXPECT_EQ(self_update::kind_of("a.tar.gz"), self_update::package_kind::unknown);
}

TEST(UpdateInstall, CommandsAreArgumentVectorsThatRunUnattended) {
  typedef std::vector<std::string> argv;
  self_update::installer_tools none;
  self_update::installer_tools all;
  all.apt_get = all.dnf = all.yum = true;

  EXPECT_EQ(self_update::install_command(self_update::package_kind::msi, "C:\\t\\a.msi", "C:\\t\\a.log", none),
            argv({"msiexec", "/i", "C:\\t\\a.msi", "/qn", "/norestart", "/l*v", "C:\\t\\a.log"}));

  // The folder the agent is in is handed to the installer, which would
  // otherwise move an agent installed elsewhere to its default folder.
  self_update::installer_tools elsewhere;
  elsewhere.install_location = "C:\\Monitoring\\NSC\\";
  EXPECT_EQ(self_update::install_command(self_update::package_kind::msi, "C:\\t\\a.msi", "C:\\t\\a.log", elsewhere),
            argv({"msiexec", "/i", "C:\\t\\a.msi", "/qn", "/norestart", "/l*v", "C:\\t\\a.log", "INSTALLLOCATION=C:\\Monitoring\\NSC"}));

  const argv apt = self_update::install_command(self_update::package_kind::deb, "/t/a.deb", "", all);
  EXPECT_EQ(apt.front(), "apt-get");
  EXPECT_EQ(apt.back(), "/t/a.deb");
  EXPECT_NE(std::find(apt.begin(), apt.end(), "-y"), apt.end());
  EXPECT_NE(std::find(apt.begin(), apt.end(), "Dpkg::Options::=--force-confold"), apt.end());
  EXPECT_EQ(self_update::install_command(self_update::package_kind::deb, "/t/a.deb", "", none),
            argv({"dpkg", "--force-confold", "--force-confdef", "-i", "/t/a.deb"}));

  EXPECT_EQ(self_update::install_command(self_update::package_kind::rpm, "/t/a.rpm", "", all), argv({"dnf", "install", "-y", "/t/a.rpm"}));
  self_update::installer_tools yum_only;
  yum_only.yum = true;
  EXPECT_EQ(self_update::install_command(self_update::package_kind::rpm, "/t/a.rpm", "", yum_only), argv({"yum", "install", "-y", "/t/a.rpm"}));
  EXPECT_EQ(self_update::install_command(self_update::package_kind::rpm, "/t/a.rpm", "", none), argv({"rpm", "-U", "/t/a.rpm"}));

  // Going back to an older package takes another form everywhere but dpkg.
  self_update::installer_tools back = all;
  back.downgrade = true;
  const argv apt_back = self_update::install_command(self_update::package_kind::deb, "/t/a.deb", "", back);
  EXPECT_NE(std::find(apt_back.begin(), apt_back.end(), "--allow-downgrades"), apt_back.end());
  EXPECT_EQ(apt_back.back(), "/t/a.deb");
  EXPECT_EQ(std::find(apt.begin(), apt.end(), "--allow-downgrades"), apt.end());
  EXPECT_EQ(self_update::install_command(self_update::package_kind::rpm, "/t/a.rpm", "", back), argv({"dnf", "downgrade", "-y", "/t/a.rpm"}));
  yum_only.downgrade = true;
  EXPECT_EQ(self_update::install_command(self_update::package_kind::rpm, "/t/a.rpm", "", yum_only), argv({"yum", "downgrade", "-y", "/t/a.rpm"}));
  self_update::installer_tools none_back;
  none_back.downgrade = true;
  EXPECT_EQ(self_update::install_command(self_update::package_kind::rpm, "/t/a.rpm", "", none_back), argv({"rpm", "-U", "--oldpackage", "/t/a.rpm"}));

  EXPECT_EQ(self_update::install_command(self_update::package_kind::pkg, "/t/a.pkg", "", none),
            argv({"/usr/sbin/installer", "-pkg", "/t/a.pkg", "-target", "/"}));
  EXPECT_TRUE(self_update::install_command(self_update::package_kind::unknown, "/t/a.zip", "", all).empty());
}

// --- redirects ---------------------------------------------------------------

TEST(UpdateRedirect, FollowsAbsoluteAndServerRelativeLocations) {
  std::string next, error;
  ASSERT_TRUE(self_update::resolve_redirect("https://github.com/a/b", "https://objects.example.com/x?y=1", next, error)) << error;
  EXPECT_EQ(next, "https://objects.example.com/x?y=1");
  ASSERT_TRUE(self_update::resolve_redirect("https://github.com/a/b?q=1", "/c/d", next, error)) << error;
  EXPECT_EQ(next, "https://github.com/c/d");
  ASSERT_TRUE(self_update::resolve_redirect("http://mirror.local:8080/a", "/c", next, error)) << error;
  EXPECT_EQ(next, "http://mirror.local:8080/c");
  // A plain mirror may move to https, never the other way round.
  ASSERT_TRUE(self_update::resolve_redirect("http://mirror.local/a", "https://mirror.local/a", next, error)) << error;
}

TEST(UpdateRedirect, RefusesDowngradesAndNonsense) {
  std::string next, error;
  EXPECT_FALSE(self_update::resolve_redirect("https://github.com/a", "http://evil.example/x", next, error));
  EXPECT_NE(error.find("unencrypted"), std::string::npos) << error;
  EXPECT_FALSE(self_update::resolve_redirect("https://github.com/a", "", next, error));
  EXPECT_FALSE(self_update::resolve_redirect("https://github.com/a", "ftp://x/y", next, error));
  EXPECT_FALSE(self_update::resolve_redirect("https://github.com/a", "//evil.example/x", next, error));
  EXPECT_FALSE(self_update::resolve_redirect("https://github.com/a", "relative/path", next, error));
  EXPECT_FALSE(self_update::resolve_redirect("https://github.com/a", "https://x/y\r\nHost: z", next, error));
}
