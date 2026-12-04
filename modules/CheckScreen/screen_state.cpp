// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "screen_state.hpp"

#include <boost/filesystem.hpp>
#include <fstream>
#include <sstream>
#include <vector>

#include "helper_protocol.hpp"

namespace check_screen {

namespace {

std::vector<std::string> split_tabs(const std::string &line) {
  std::vector<std::string> out;
  std::string::size_type start = 0;
  for (;;) {
    const std::string::size_type tab = line.find('\t', start);
    out.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
    if (tab == std::string::npos) break;
    start = tab + 1;
  }
  return out;
}

}  // namespace

bool reference_store::load(const std::string &path, std::string &error) {
  refs_.clear();
  boost::system::error_code ec;
  if (!boost::filesystem::exists(boost::filesystem::path(path), ec)) return true;
  std::ifstream in(boost::filesystem::path(path).string().c_str(), std::ios::binary);
  if (!in) {
    error = "Failed to read " + path;
    return false;
  }
  std::map<std::string, reference> loaded;
  std::string line;
  int number = 0;
  while (std::getline(in, line)) {
    ++number;
    if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
    if (line.empty() || line[0] == '#') continue;
    const std::vector<std::string> raw = split_tabs(line);
    std::string name, area, monitor;
    reference ref;
    bool ok = raw.size() == 4 && protocol::unescape(raw[0], name) && protocol::unescape(raw[1], monitor) && protocol::unescape(raw[2], area) &&
              from_hex(raw[3], ref.sig) && !name.empty();
    if (ok) {
      std::istringstream ms(monitor);
      ok = static_cast<bool>(ms >> ref.monitor) && ms.eof() && ref.monitor >= 0;
    }
    if (!ok) {
      std::ostringstream ss;
      ss << "Malformed reference on line " << number << " of " << path << ": learn the region again";
      error = ss.str();
      return false;
    }
    ref.area = area;
    loaded[name] = ref;
  }
  refs_ = loaded;
  return true;
}

bool reference_store::save(const std::string &path, std::string &error) const {
  const boost::filesystem::path target(path);
  const boost::filesystem::path tmp = target.parent_path() / (target.filename().string() + ".tmp");
  boost::system::error_code ec;
  if (!target.parent_path().empty()) boost::filesystem::create_directories(target.parent_path(), ec);
  {
    std::ofstream out(tmp.string().c_str(), std::ios::binary | std::ios::trunc);
    if (!out) {
      error = "Failed to write " + tmp.string();
      return false;
    }
    out << "# NSClient++ CheckScreen references: 32x32 colour signatures learned with `nscp screen --learn`. Not images.\n";
    for (const auto &e : refs_) {
      std::ostringstream mon;
      mon << e.second.monitor;
      out << protocol::escape(e.first) << '\t' << mon.str() << '\t' << protocol::escape(e.second.area) << '\t' << to_hex(e.second.sig) << '\n';
    }
    out.flush();
    if (!out) {
      error = "Failed to write " + tmp.string();
      return false;
    }
  }
  boost::filesystem::rename(tmp, target, ec);
  if (ec) {
    error = "Failed to replace " + path + ": " + ec.message();
    boost::filesystem::remove(tmp, ec);
    return false;
  }
  return true;
}

const reference *reference_store::find(const std::string &name, const int monitor, const std::string &area) const {
  const reference *ref = find_any(name);
  if (ref == nullptr || ref->monitor != monitor || ref->area != area) return nullptr;
  return ref;
}

const reference *reference_store::find_any(const std::string &name) const {
  const auto it = refs_.find(name);
  return it == refs_.end() ? nullptr : &it->second;
}

long long change_tracker::observe(const std::string &region, const std::string &geometry, const signature &sig, const cell_mask &mask,
                                  const long long now) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = entries_.find(region);
  if (it == entries_.end() || it->second.geometry != geometry) {
    entry e;
    e.geometry = geometry;
    e.last = sig;
    e.changed_at = now;
    entries_[region] = e;
    return 0;
  }
  entry &e = it->second;
  // Compared with the content as it was at the last change, not with the
  // previous capture: a slow fade that never moves a cell past the floor
  // between two checks still adds up to a change.
  if (differs(sig, e.last, mask)) {
    e.changed_at = now;
    e.last = sig;
  }
  const long long age = now - e.changed_at;
  return age < 0 ? 0 : age;
}

void change_tracker::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  entries_.clear();
}

}  // namespace check_screen
