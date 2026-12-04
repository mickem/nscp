// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <map>
#include <mutex>
#include <string>

#include "screen_signature.hpp"

// What the agent remembers between checks: the learned references (on disk,
// written by `nscp screen --learn`) and, per region, when its content last
// changed (in memory). The helper is stateless; this is all of the state.
namespace check_screen {

struct reference {
  int monitor = 0;
  std::string area;  // the region's area as it was when learned
  signature sig;
};

// The learned references, one per region name. A reference remembers the
// geometry it was learned with, so moving a region's area or monitor makes
// it stale (has_reference reads false) instead of comparing different parts
// of the screen.
//
// File format, one reference per line, tab-separated and escaped as the
// helper protocol escapes fields:  name  monitor  area  hex-signature
// Lines starting with # are comments.
class reference_store {
  std::map<std::string, reference> refs_;

 public:
  // A missing file is an empty store (nothing learned yet), not an error.
  // False, with `error`, for a file that exists but cannot be read or holds
  // a malformed line; the store is then left empty.
  bool load(const std::string &path, std::string &error);
  // Written to a temporary file beside `path` and renamed over it, so a
  // check reading concurrently sees the old file or the new one, never half.
  bool save(const std::string &path, std::string &error) const;

  // The reference for `name`, only when it was learned with this geometry.
  const reference *find(const std::string &name, int monitor, const std::string &area) const;
  // Whatever is stored for `name`, whatever its geometry.
  const reference *find_any(const std::string &name) const;
  void set(const std::string &name, const reference &ref) { refs_[name] = ref; }
  bool erase(const std::string &name) { return refs_.erase(name) > 0; }
  std::size_t size() const { return refs_.size(); }
};

// When each region last changed, measured between successive captures. The
// first capture of a region (and the first after its geometry or mask
// changed) starts the clock at zero. Thread-safe: checks run concurrently.
class change_tracker {
  struct entry {
    std::string geometry;
    signature last;
    long long changed_at = 0;
  };
  std::map<std::string, entry> entries_;
  std::mutex mutex_;

 public:
  // Record a capture taken at `now` (seconds) and return how long the region
  // has been unchanged. `geometry` identifies the region's monitor, area and
  // mask; when it differs from the last capture's the history restarts.
  long long observe(const std::string &region, const std::string &geometry, const signature &sig, const cell_mask &mask, long long now);
  void clear();
};

}  // namespace check_screen
