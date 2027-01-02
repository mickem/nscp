// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cctype>
#include <map>
#include <memory>
#include <nscapi/protobuf/metrics.hpp>
#include <set>
#include <string>
#include <utility>
#include <vector>

// How much of a module's metrics it publishes: per module, with a per-section
// override, the way fact sets are switched on and off.
//
//   [/settings/system/unix/metrics]
//   default = full        ; off, summary or full
//   network = summary     ; empty (the default) inherits `default`
//   process_history = off
//
// `full` is what every module published before the setting existed, byte for
// byte. `off` leaves the section's child bundle out entirely; with `default =
// off` and nothing turned back on the module publishes nothing at all, its
// loose top-level metrics included. `summary` keeps a section's aggregates and
// drops its per-instance samples: the `total` row of the CPU section, the
// `_Total` disk, a process count. It is strictly a subset of `full` - nothing
// is renamed or moved - so a dashboard built on a summary keeps working when
// the section is turned back up to full.
//
// The level only decides what fetchMetrics hands the core. It never stops a
// collector and never changes what a check command sees.
//
// A reload re-enters loadModuleEx while the core's metrics thread may be
// inside fetchMetrics, so a module never edits a policy in place: it builds a
// fresh, immutable one from the settings and swaps it into a `policy_holder`,
// and fetchMetrics takes one copy at the start of the round.
namespace nscapi {
namespace metrics_level {

enum class level { off, summary, full };

inline std::string to_string(const level l) {
  switch (l) {
    case level::off:
      return "off";
    case level::summary:
      return "summary";
    default:
      return "full";
  }
}

namespace detail {
inline std::string normalise(const std::string &text) {
  std::string::size_type begin = 0;
  std::string::size_type end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
  std::string out = text.substr(begin, end - begin);
  for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}
}  // namespace detail

// Reads a level, case-insensitively and ignoring surrounding blanks. Besides
// the three names, the spellings a boolean key would take are accepted, so a
// section someone switched with `true`/`false` means what it looks like:
// `true`, `on`, `yes` and `1` are full; `false`, `no` and `0` are off.
// Returns false, leaving `out` untouched, for anything else - an empty string
// included, which a caller treats as "not set".
inline bool parse(const std::string &text, level &out) {
  const std::string v = detail::normalise(text);
  if (v == "full" || v == "true" || v == "on" || v == "yes" || v == "1") {
    out = level::full;
    return true;
  }
  if (v == "summary") {
    out = level::summary;
    return true;
  }
  if (v == "off" || v == "false" || v == "no" || v == "0") {
    out = level::off;
    return true;
  }
  return false;
}

// The module-wide level and the sections that override it. Immutable once
// built: see policy_holder.
class policy {
 public:
  policy() : default_(level::full) {}
  explicit policy(const level default_level, std::map<std::string, level> overrides = std::map<std::string, level>())
      : default_(default_level), overrides_(std::move(overrides)) {}

  level default_level() const { return default_; }

  // The level a section is published at: its own, or the module's default
  // when it has none.
  level level_for(const std::string &section) const {
    const std::map<std::string, level>::const_iterator it = overrides_.find(section);
    return it == overrides_.end() ? default_ : it->second;
  }
  bool publishes(const std::string &section) const { return level_for(section) != level::off; }

  // False only when the default is off and no section is turned back on: the
  // one case where a module publishes no bundle at all, not even its loose
  // top-level metrics (such as `system.refresh_interval`).
  bool publishes_anything() const {
    if (default_ != level::off) return true;
    for (const std::pair<const std::string, level> &o : overrides_) {
      if (o.second != level::off) return true;
    }
    return false;
  }

  // True when every section is published in full: the policy every module
  // starts with, which changes nothing.
  bool is_full() const {
    if (default_ != level::full) return false;
    for (const std::pair<const std::string, level> &o : overrides_) {
      if (o.second != level::full) return false;
    }
    return true;
  }

 private:
  level default_;
  std::map<std::string, level> overrides_;
};

// The raw strings of a module's `metrics` section, as the settings registry
// fills them in: `default` and one entry per section key, empty when unset.
struct settings_values {
  std::string default_value = "full";
  std::map<std::string, std::string> sections;
};

// Builds a policy from the raw settings. A value that is not a level is
// reported in `errors` (one line each, naming `path` and the key) and then
// ignored: an unknown default reads as full, an unknown section value
// inherits the default. Neither is fatal - a typo must not switch a module's
// metrics off.
inline std::shared_ptr<const policy> make_policy(const settings_values &values, const std::string &path, std::vector<std::string> &errors) {
  level default_level = level::full;
  if (!detail::normalise(values.default_value).empty() && !parse(values.default_value, default_level)) {
    errors.push_back("Invalid metrics level '" + values.default_value + "' for 'default' in " + path + " (expected off, summary or full): publishing in full");
    default_level = level::full;
  }
  std::map<std::string, level> overrides;
  for (const std::pair<const std::string, std::string> &s : values.sections) {
    if (detail::normalise(s.second).empty()) continue;
    level l = level::full;
    if (parse(s.second, l)) {
      overrides[s.first] = l;
    } else {
      errors.push_back("Invalid metrics level '" + s.second + "' for '" + s.first + "' in " + path +
                       " (expected off, summary or full, or empty to inherit): using the default (" + to_string(default_level) + ")");
    }
  }
  return std::make_shared<const policy>(default_level, std::move(overrides));
}

// The policy a module publishes with, swapped whole on a reload. The metrics
// thread reads it with get() and keeps that copy for the round, so it never
// sees half of an old configuration and half of a new one.
class policy_holder {
 public:
  policy_holder() : policy_(std::make_shared<const policy>()) {}

  std::shared_ptr<const policy> get() const {
    const std::shared_ptr<const policy> p = std::atomic_load(&policy_);
    return p ? p : std::make_shared<const policy>();
  }
  void set(std::shared_ptr<const policy> p) {
    if (!p) p = std::make_shared<const policy>();
    std::atomic_store(&policy_, std::move(p));
  }

 private:
  std::shared_ptr<const policy> policy_;
};

// The label values that mark a sample as an aggregate rather than one
// instance: `total` (the CPU-load row, and the totals this setting added to
// the network and disk-free sections) and `_Total` (the disk-I/O row, named
// after the Windows performance-counter instance it mirrors on both
// platforms).
inline bool is_aggregate_label(const std::string &value) { return value == "total" || value == "_Total"; }

// Whether a metric survives a summary: one with no dimension at all (a count,
// a loose value) or one measured on an aggregate. Deciding on the labels
// rather than on the key is what keeps the rule the same in every section,
// whatever its keys look like, and what makes a summary a strict subset of
// full by construction - it only ever removes.
//
// What a sample was measured on is its first dimension: for_instance() puts
// the instance there, and so does every producer that spells its labels out.
// A later dimension is a breakdown of the value rather than an instance - the
// `mode` of CPU time, next to the `core` it was measured on - so the total row
// of such a family is `core="total", mode="user"`: still the aggregate, and
// kept. A later dimension that merely reads `total` keeps nothing: a guest
// that happens to be named total is still one guest.
inline bool kept_in_summary(const PB::Metrics::Metric &metric) {
  if (metric.dims_size() == 0) return true;
  return is_aggregate_label(metric.dims(0).value());
}

// Reduces a section to the metrics kept_in_summary() keeps, preserving their
// order. Child bundles are reduced the same way.
inline void summarise(PB::Metrics::MetricsBundle *section) {
  google::protobuf::RepeatedPtrField<PB::Metrics::Metric> *values = section->mutable_value();
  int kept = 0;
  for (int i = 0; i < values->size(); ++i) {
    if (!kept_in_summary(values->Get(i))) continue;
    if (kept != i) values->SwapElements(kept, i);
    ++kept;
  }
  if (kept < values->size()) values->DeleteSubrange(kept, values->size() - kept);
  for (int i = 0; i < section->children_size(); ++i) summarise(section->mutable_children(i));
}

// Applies a policy to a module's top bundle, whose children are its sections:
// a section that is off is removed, and a section at summary that is listed in
// `summarisable` is reduced with summarise(). A section not listed there has
// no aggregate to fall back on (temperature per zone, a frequency per core),
// so summary publishes it in full rather than empty.
inline void apply(const policy &p, PB::Metrics::MetricsBundle *top, const std::set<std::string> &summarisable) {
  if (p.is_full()) return;
  google::protobuf::RepeatedPtrField<PB::Metrics::MetricsBundle> *children = top->mutable_children();
  int kept = 0;
  for (int i = 0; i < children->size(); ++i) {
    const std::string &key = children->Get(i).key();
    const level l = p.level_for(key);
    if (l == level::off) continue;
    if (l == level::summary && summarisable.count(key) > 0) summarise(children->Mutable(i));
    if (kept != i) children->SwapElements(kept, i);
    ++kept;
  }
  if (kept < children->size()) children->DeleteSubrange(kept, children->size() - kept);
}

// Applies a module-wide level to the bundles a module publishes whole, with no
// sections a level could pick out: the Hyper-V bundle, whose per-VM samples sit
// next to the host counters, and whatever bundles Python scripts return. `first`
// is the index in `response` of the module's first bundle, so the bundles other
// modules put there before it are left alone. Off removes the module's bundles;
// summary reduces each with summarise(), which keeps what has no label or only
// aggregate ones; full changes nothing.
inline void apply_whole(const level l, PB::Metrics::MetricsMessage::Response *response, const int first = 0) {
  if (l == level::full || first < 0 || first >= response->bundles_size()) return;
  if (l == level::off) {
    response->mutable_bundles()->DeleteSubrange(first, response->bundles_size() - first);
    return;
  }
  for (int i = first; i < response->bundles_size(); ++i) summarise(response->mutable_bundles(i));
}

// One key of a module's `metrics` section, for the module's settings loop.
struct section_key {
  const char *key;
  const char *title;
  const char *description;
};

inline std::string default_key_title() { return "Metrics level"; }
// `default` of a module with sections. `instances` names what a summary drops,
// in the module's own words ("per node, per guest").
inline std::string default_key_description(const std::string &instances) {
  return "How much of this module's metrics to publish (on /api/v2/metrics, /api/v2/openmetrics, the web UI dashboard and every metrics "
         "consumer): full (the default) publishes everything; summary keeps each section's totals and drops its per-instance samples "
         "(" +
         instances +
         "), and is a strict subset of full - no key moves; off publishes nothing. The other keys in this "
         "section override it for one section, and an empty one inherits it. Also accepted: true, on, yes, 1 (full) and false, no, 0 (off). "
         "Only what is published changes: collectors keep running and checks see the same data.";
}
inline std::string default_key_description() { return default_key_description("per core, per interface, per disk"); }

// `default` of a module that publishes its metrics whole, with no sections to
// set one by one. `summary` says what a summary does to them.
inline std::string whole_key_description(const std::string &summary) {
  return "How much of this module's metrics to publish (on /api/v2/metrics, /api/v2/openmetrics, the web UI dashboard and every metrics "
         "consumer): full (the default) publishes everything and off publishes nothing. " +
         summary +
         " Also accepted: true, on, yes, 1 (full) and false, no, 0 (off). Only what is published changes: collectors keep running and checks "
         "see the same data.";
}

}  // namespace metrics_level
}  // namespace nscapi
