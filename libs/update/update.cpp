// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <algorithm>
#include <boost/json.hpp>
#include <cctype>
#include <onboarding/sync.hpp>
#include <sstream>
#include <update/update.hpp>

namespace json = boost::json;

namespace {

// Present so that a change to what is signed is a verification failure rather
// than a silent reinterpretation, and so a signature made with the release key
// for anything else can never pass as a manifest.
const char kManifestDomain[] = "nsclient-release/manifest/v1";

// The manifest layout this build reads. A release that needs a reader to
// understand something new raises it, and older agents then decline the
// update instead of misreading it.
const long long kManifestSchema = 1;

const std::size_t kMaxAssets = 512;

std::string to_std(const json::string &s) { return std::string(s.data(), s.size()); }

bool get_string(const json::object &o, const char *key, std::string &out) {
  const json::value *v = o.if_contains(key);
  if (v == nullptr || !v->is_string()) return false;
  out = to_std(v->as_string());
  return true;
}

bool is_hex64(const std::string &s) {
  if (s.size() != 64) return false;
  return std::all_of(s.begin(), s.end(), [](const unsigned char c) { return std::isdigit(c) || (c >= 'a' && c <= 'f'); });
}

// A name that is safe as a single path component and as a command-line
// argument on every platform: no separators, no spaces, no quotes, and not
// something that starts with a dash or a dot.
bool is_safe_file_name(const std::string &s) {
  if (s.empty() || s.size() > 128) return false;
  if (s[0] == '.' || s[0] == '-') return false;
  if (s.find("..") != std::string::npos) return false;
  return std::all_of(s.begin(), s.end(), [](const unsigned char c) { return std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '+'; });
}

bool starts_with(const std::string &s, const std::string &prefix) { return s.compare(0, prefix.size(), prefix) == 0; }
bool ends_with(const std::string &s, const std::string &suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// "9.4" -> "9", "24.04" -> "24".
std::string major_of(const std::string &version_id) { return version_id.substr(0, version_id.find('.')); }

bool has(const std::vector<std::string> &list, const std::string &item) { return std::find(list.begin(), list.end(), item) != list.end(); }

}  // namespace

namespace self_update {

// --- versions ----------------------------------------------------------------

std::string version::to_string() const {
  std::string out;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i) out += '.';
    out += std::to_string(parts[i]);
  }
  return out;
}

bool parse_version(const std::string &text, version &out) {
  std::string s = text.substr(0, text.find(' '));
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
  if (s.empty()) return false;
  std::vector<unsigned long> parts;
  std::size_t pos = 0;
  while (true) {
    const std::size_t dot = s.find('.', pos);
    const std::string part = s.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
    // Up to six digits: more is not a version, and it keeps the conversion
    // below from ever overflowing.
    if (part.empty() || part.size() > 6 || !std::all_of(part.begin(), part.end(), [](const unsigned char c) { return std::isdigit(c) != 0; })) return false;
    parts.push_back(std::stoul(part));
    if (dot == std::string::npos) break;
    pos = dot + 1;
  }
  if (parts.size() > 4) return false;
  out.parts = parts;
  return true;
}

int compare(const version &left, const version &right) {
  const std::size_t n = (std::max)(left.parts.size(), right.parts.size());
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned long l = i < left.parts.size() ? left.parts[i] : 0;
    const unsigned long r = i < right.parts.size() ? right.parts[i] : 0;
    if (l != r) return l < r ? -1 : 1;
  }
  return 0;
}

// --- the signed manifest -----------------------------------------------------

const manifest_asset *manifest::find(const std::string &name) const {
  for (const manifest_asset &a : assets) {
    if (a.name == name) return &a;
  }
  return nullptr;
}

std::string manifest_file_name(const std::string &version) { return "NSCP-" + version + "-manifest.json"; }

std::string manifest_signing_bytes(const std::string &manifest_bytes) {
  std::string out(kManifestDomain);
  out.push_back('\0');
  out += manifest_bytes;
  return out;
}

bool verify_manifest(const std::vector<std::string> &public_keys_pem, const std::string &manifest_bytes, const std::string &signature_b64, std::string &error) {
  if (public_keys_pem.empty()) {
    error = "no release public key to verify against";
    return false;
  }
  // A signature file is one base64 line; tolerate the newline a tool leaves.
  std::string signature = signature_b64;
  while (!signature.empty() && std::isspace(static_cast<unsigned char>(signature.back()))) signature.pop_back();
  const std::string message = manifest_signing_bytes(manifest_bytes);
  std::string last_error;
  for (const std::string &key : public_keys_pem) {
    if (onboarding::verify_ed25519(key, message, signature, last_error)) return true;
  }
  error =
      public_keys_pem.size() == 1 ? last_error : "not signed by any of the " + std::to_string(public_keys_pem.size()) + " release keys (" + last_error + ")";
  return false;
}

bool parse_manifest(const std::string &manifest_bytes, manifest &out, std::string &error) {
  try {
    const json::value root = json::parse(manifest_bytes);
    if (!root.is_object()) {
      error = "the manifest is not a JSON object";
      return false;
    }
    const json::object &o = root.as_object();
    const json::value *schema = o.if_contains("schema");
    if (schema == nullptr || !schema->is_int64()) {
      error = "the manifest has no schema number";
      return false;
    }
    if (schema->as_int64() != kManifestSchema) {
      error = "the manifest uses schema " + std::to_string(schema->as_int64()) + ", this version reads schema " + std::to_string(kManifestSchema) +
              ": update to an intermediate release first";
      return false;
    }
    manifest m;
    if (!get_string(o, "product", m.product) || m.product != "nsclient++") {
      error = "the manifest is not for NSClient++";
      return false;
    }
    version parsed;
    if (!get_string(o, "version", m.version) || !parse_version(m.version, parsed) || parsed.to_string() != m.version) {
      error = "the manifest has no usable version";
      return false;
    }
    const json::value *assets = o.if_contains("assets");
    if (assets == nullptr || !assets->is_array()) {
      error = "the manifest lists no assets";
      return false;
    }
    if (assets->as_array().size() > kMaxAssets) {
      error = "the manifest lists too many assets";
      return false;
    }
    const std::string prefix = "NSCP-" + m.version + "-";
    for (const json::value &v : assets->as_array()) {
      if (!v.is_object()) {
        error = "the manifest has an asset that is not an object";
        return false;
      }
      const json::object &ao = v.as_object();
      manifest_asset a;
      if (!get_string(ao, "name", a.name) || !is_safe_file_name(a.name) || !starts_with(a.name, prefix)) {
        error = "the manifest has an asset with an unusable name";
        return false;
      }
      if (!get_string(ao, "sha256", a.sha256) || !is_hex64(a.sha256)) {
        error = "the manifest has no SHA-256 for " + a.name;
        return false;
      }
      const json::value *size = ao.if_contains("size");
      if (size == nullptr || !size->is_int64() || size->as_int64() <= 0) {
        error = "the manifest has no size for " + a.name;
        return false;
      }
      a.size = static_cast<unsigned long long>(size->as_int64());
      if (m.find(a.name) != nullptr) {
        error = "the manifest lists " + a.name + " twice";
        return false;
      }
      m.assets.push_back(a);
    }
    out = m;
    return true;
  } catch (const std::exception &e) {
    error = std::string("the manifest is not valid JSON: ") + e.what();
    return false;
  }
}

// --- the release listing -----------------------------------------------------

std::string release::url_of(const std::string &name) const {
  for (const release_asset &a : assets) {
    if (a.name == name) return a.url;
  }
  return "";
}

bool parse_release(const std::string &payload, const bool include_prerelease, release &out, std::string &error) {
  try {
    const json::value root = json::parse(payload);
    const auto pick = [&](const json::object &o) -> bool {
      const json::value *draft = o.if_contains("draft");
      if (draft != nullptr && draft->is_bool() && draft->as_bool()) return false;
      const json::value *pre = o.if_contains("prerelease");
      const bool is_pre = pre != nullptr && pre->is_bool() && pre->as_bool();
      if (is_pre && !include_prerelease) return false;
      release r;
      if (!get_string(o, "tag_name", r.tag)) return false;
      r.prerelease = is_pre;
      const json::value *assets = o.if_contains("assets");
      if (assets != nullptr && assets->is_array()) {
        for (const json::value &v : assets->as_array()) {
          if (!v.is_object()) continue;
          release_asset a;
          if (get_string(v.as_object(), "name", a.name) && get_string(v.as_object(), "browser_download_url", a.url)) r.assets.push_back(a);
        }
      }
      out = r;
      return true;
    };
    if (root.is_array()) {
      for (const json::value &v : root.as_array()) {
        if (v.is_object() && pick(v.as_object())) return true;
      }
      error = include_prerelease ? "no release found" : "no stable release found";
      return false;
    }
    if (root.is_object()) {
      if (pick(root.as_object())) return true;
      error = "the release is a draft or a pre-release (pass --prerelease to accept pre-releases)";
      return false;
    }
    error = "unexpected JSON in the release listing";
    return false;
  } catch (const std::exception &e) {
    error = std::string("the release listing is not valid JSON: ") + e.what();
    return false;
  }
}

// --- choosing the package ----------------------------------------------------

void apply_os_release(const distro_release::info &release, platform &out) {
  // IDs are lowercase by specification; lowered anyway, since a package is
  // chosen by comparing them.
  out.distro_id = lower(release.distribution);
  out.distro_version = lower(release.version);
  out.distro_codename = lower(release.codename);
  out.distro_like.clear();
  for (const std::string &parent : release.like()) out.distro_like.push_back(lower(parent));
}

bool select_asset_suffix(const platform &host, std::string &suffix, std::string &error) {
  if (host.os == "windows") {
    if (host.legacy_windows) {
      if (host.arch != "x86") {
        error = "no legacy package is built for " + host.arch;
        return false;
      }
      suffix = "Win32-legacy-xp.msi";
    } else if (host.arch == "x64") {
      suffix = "x64.msi";
    } else if (host.arch == "x86") {
      suffix = "Win32.msi";
    } else if (host.arch == "arm64") {
      suffix = "ARM64.msi";
    } else {
      error = "no Windows package is built for " + host.arch;
      return false;
    }
    return true;
  }
  if (host.os == "macos") {
    if (host.arch != "arm64") {
      error = "the macOS package is built for Apple silicon only, this is " + host.arch;
      return false;
    }
    suffix = "macos-arm64.pkg";
    return true;
  }
  if (host.os != "linux") {
    error = "no package is built for " + (host.os.empty() ? std::string("this platform") : host.os);
    return false;
  }
  if (host.arch != "x64" && host.arch != "arm64") {
    error = "no Linux package is built for " + host.arch;
    return false;
  }
  const std::string detected =
      (host.distro_id.empty() ? std::string("an unidentified distribution") : host.distro_id) + (host.distro_version.empty() ? "" : " " + host.distro_version);
  const std::string deb_arch = host.arch == "x64" ? "amd64" : "arm64";
  const std::string rpm_arch = host.arch == "x64" ? "x86_64" : "aarch64";
  if (host.distro_id == "ubuntu") {
    if (host.distro_version != "24.04") {
      error = "the Ubuntu package is built for 24.04, this is " + detected;
      return false;
    }
    suffix = "ubuntu-24.04-" + deb_arch + ".deb";
    return true;
  }
  // Raspberry Pi OS and Proxmox VE are Debian with another ID.
  if (host.distro_id == "debian" || host.distro_id == "raspbian" ||
      (host.distro_id != "ubuntu" && has(host.distro_like, "debian") && !has(host.distro_like, "ubuntu"))) {
    if (host.distro_codename != "trixie" && major_of(host.distro_version) != "13") {
      error = "the Debian package is built for 13 (trixie), this is " + detected;
      return false;
    }
    suffix = "debian-trixie-" + deb_arch + ".deb";
    return true;
  }
  const bool rhel_family = host.distro_id == "rocky" || host.distro_id == "rhel" || host.distro_id == "almalinux" || host.distro_id == "centos" ||
                           host.distro_id == "ol" || has(host.distro_like, "rhel");
  if (rhel_family) {
    const std::string major = major_of(host.distro_version);
    if (major != "9" && major != "10") {
      error = "the RPM packages are built for Enterprise Linux 9 and 10, this is " + detected;
      return false;
    }
    suffix = "rocky-" + major + "-" + rpm_arch + ".rpm";
    return true;
  }
  error = "no package is built for " + detected + " (pass --asset to choose one yourself)";
  return false;
}

std::string asset_file_name(const std::string &version, const std::string &suffix) { return "NSCP-" + version + "-" + suffix; }

// --- installing --------------------------------------------------------------

package_kind kind_of(const std::string &file_name) {
  const std::string name = lower(file_name);
  if (ends_with(name, ".msi")) return package_kind::msi;
  if (ends_with(name, ".deb")) return package_kind::deb;
  if (ends_with(name, ".rpm")) return package_kind::rpm;
  if (ends_with(name, ".pkg")) return package_kind::pkg;
  return package_kind::unknown;
}

std::vector<std::string> install_command(const package_kind kind, const std::string &file, const std::string &log_file, const installer_tools &tools) {
  switch (kind) {
    case package_kind::msi: {
      std::vector<std::string> command = {"msiexec", "/i", file, "/qn", "/norestart", "/l*v", log_file};
      std::string location = tools.install_location;
      // A trailing backslash would escape the quote that closes the value
      // on the command line.
      while (location.size() > 3 && (location.back() == '\\' || location.back() == '/')) location.pop_back();
      if (!location.empty()) command.push_back("INSTALLLOCATION=" + location);
      return command;
    }
    case package_kind::deb:
      // apt-get rather than dpkg so a dependency the new version gained is
      // pulled in. --force-confold: an unattended upgrade keeps the
      // configuration files the operator changed instead of stopping to ask.
      if (tools.apt_get) {
        std::vector<std::string> command = {"apt-get", "install", "-y", "--no-install-recommends"};
        // Without it apt-get refuses an older package once -y is given.
        if (tools.downgrade) command.push_back("--allow-downgrades");
        for (const char *arg : {"-o", "Dpkg::Options::=--force-confold", "-o", "Dpkg::Options::=--force-confdef"}) command.push_back(arg);
        command.push_back(file);
        return command;
      }
      // dpkg installs an older version as asked, with a warning.
      return {"dpkg", "--force-confold", "--force-confdef", "-i", file};
    case package_kind::rpm:
      // `install` of an older package is "nothing to do" to dnf and yum.
      if (tools.dnf) return {"dnf", tools.downgrade ? "downgrade" : "install", "-y", file};
      if (tools.yum) return {"yum", tools.downgrade ? "downgrade" : "install", "-y", file};
      if (tools.downgrade) return {"rpm", "-U", "--oldpackage", file};
      return {"rpm", "-U", file};
    case package_kind::pkg:
      return {"/usr/sbin/installer", "-pkg", file, "-target", "/"};
    case package_kind::unknown:
      break;
  }
  return {};
}

// --- urls --------------------------------------------------------------------

bool resolve_redirect(const std::string &current_url, const std::string &location, std::string &next_url, std::string &error) {
  if (location.empty() || std::any_of(location.begin(), location.end(), [](const unsigned char c) { return c <= ' ' || c == 0x7f; })) {
    error = "redirected without a usable location";
    return false;
  }
  const std::size_t scheme_end = current_url.find("://");
  if (scheme_end == std::string::npos) {
    error = "cannot follow a redirect from " + current_url;
    return false;
  }
  const std::string scheme = lower(current_url.substr(0, scheme_end));
  std::string next;
  if (location[0] == '/' && !(location.size() > 1 && location[1] == '/')) {
    const std::size_t path = current_url.find('/', scheme_end + 3);
    next = current_url.substr(0, path) + location;
  } else if (starts_with(lower(location), "https://") || starts_with(lower(location), "http://")) {
    next = location;
  } else {
    error = "redirected to something that is not an http(s) url";
    return false;
  }
  if (scheme == "https" && !starts_with(lower(next), "https://")) {
    error = "refusing a redirect from https to an unencrypted url";
    return false;
  }
  next_url = next;
  return true;
}

}  // namespace self_update
