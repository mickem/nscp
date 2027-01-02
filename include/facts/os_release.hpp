// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The distribution identity of a Linux host, from os-release(5). One parser
// for everything that asks which distribution this is: check_os_version and
// the os facts (CheckSystemUnix), and `nscp update`, which picks the package
// built for the host from it. Header-only, so a consumer needs nothing linked.
// The namespace is not `os_release`: macOS declares a function of that name
// (<os/object.h>), and this header is included there too.

#include <boost/algorithm/string/trim.hpp>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace distro_release {

struct info {
  std::string distribution;       // ID, e.g. "ubuntu"
  std::string distribution_name;  // NAME, e.g. "Ubuntu"
  std::string version;            // VERSION_ID, e.g. "22.04"
  std::string family;             // first token of ID_LIKE, else ID, e.g. "debian"
  std::string pretty;             // PRETTY_NAME, e.g. "Ubuntu 22.04.3 LTS"
  std::string id_like;            // ID_LIKE as written, e.g. "rhel centos fedora"
  std::string version_text;       // VERSION, e.g. "22.04.3 LTS (Jammy Jellyfish)"
  std::string codename;           // VERSION_CODENAME, e.g. "jammy"

  // ID_LIKE as the list it is: the distributions this one derives from,
  // closest first.
  std::vector<std::string> like() const {
    std::vector<std::string> out;
    std::istringstream is(id_like);
    std::string item;
    while (is >> item) out.push_back(item);
    return out;
  }
};

// Parse the shell-style key=value contents of an os-release file. Strips
// optional surrounding single/double quotes from values, and the backslashes
// that escape a character inside them.
inline info parse(const std::string &content) {
  info out;
  std::map<std::string, std::string> kv;
  std::istringstream lines(content);
  std::string line;
  while (std::getline(lines, line)) {
    boost::algorithm::trim(line);
    if (line.empty() || line[0] == '#') continue;
    const std::string::size_type eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = line.substr(0, eq);
    std::string val = line.substr(eq + 1);
    boost::algorithm::trim(key);
    boost::algorithm::trim(val);
    // Strip a single pair of surrounding quotes (os-release quoting).
    if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\''))) {
      const std::string quoted = val.substr(1, val.size() - 2);
      val.clear();
      for (std::string::size_type i = 0; i < quoted.size(); ++i) {
        // The characters the format has a shell escape: \ " ' $ and `.
        if (quoted[i] == '\\' && i + 1 < quoted.size() && std::string("\\\"'$`").find(quoted[i + 1]) != std::string::npos) ++i;
        val += quoted[i];
      }
    }
    kv[key] = val;
  }

  out.distribution = kv.count("ID") ? kv["ID"] : "";
  out.distribution_name = kv.count("NAME") ? kv["NAME"] : "";
  out.version = kv.count("VERSION_ID") ? kv["VERSION_ID"] : "";
  out.pretty = kv.count("PRETTY_NAME") ? kv["PRETTY_NAME"] : "";
  out.id_like = kv.count("ID_LIKE") ? kv["ID_LIKE"] : "";
  out.version_text = kv.count("VERSION") ? kv["VERSION"] : "";
  out.codename = kv.count("VERSION_CODENAME") ? kv["VERSION_CODENAME"] : "";
  // ID_LIKE is a space-separated list of parent distros; take the first as the
  // family, falling back to ID (a distro is its own family).
  const std::vector<std::string> parents = out.like();
  out.family = parents.empty() ? out.distribution : parents.front();
  return out;
}

// The text of one os-release file; empty when it cannot be read.
inline std::string read_text_from(const std::string &path) {
  std::ifstream ifs(path.c_str());
  if (!ifs.is_open()) return "";
  std::stringstream ss;
  ss << ifs.rdbuf();
  return ss.str();
}

// Read and parse an os-release file at an explicit path. An empty struct if
// the file is missing.
inline info read_from(const std::string &path) { return parse(read_text_from(path)); }

// The text of this host's os-release: /etc/os-release is the documented
// location, /usr/lib/os-release the vendor copy a stateless or
// read-only-root system ships instead. Empty where there is neither.
inline std::string read_text() {
  std::string content = read_text_from("/etc/os-release");
  if (content.empty()) content = read_text_from("/usr/lib/os-release");
  return content;
}

// This Linux host's distribution identity; empty fields when nothing is
// readable.
inline info read() { return parse(read_text()); }

}  // namespace distro_release
