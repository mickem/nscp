// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_tree.hpp"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/algorithm/string/join.hpp>

namespace json = boost::json;

namespace ncpa {

namespace {

// Whether `aggregate` names one of the four collapsing modes. An aggregated
// leaf always renders as a list, even though it is down to one value, because
// NCPA's get_aggregated_values hands back `[max(values)]`.
bool aggregates(const std::string &mode) { return mode == "max" || mode == "min" || mode == "sum" || mode == "avg"; }

json::value to_json(const value &v) {
  if (v.is_string) return json::value(v.text);
  if (v.is_integer) return json::value(static_cast<std::int64_t>(v.number));
  return json::value(v.number);
}

json::value values_to_json(const values_type &vals, const bool as_array) {
  if (!as_array && vals.size() == 1) return to_json(vals[0]);
  json::array out;
  out.reserve(vals.size());
  for (const value &v : vals) out.push_back(to_json(v));
  return out;
}

}  // namespace

json::object node::walk(const walk_context &ctx) const {
  json::object out;
  out[name()] = walk_body(ctx);
  return out;
}

check_result node::run_check(const walk_context & /*ctx*/, const render_options & /*ropts*/) const {
  check_result result;
  result.returncode = 3;
  result.stdout_text = "UNKNOWN: Unable to run check on node without check method. Requested '" + name() + "' node.";
  return result;
}

node_ptr node::find(const std::string & /*child*/) const { return {}; }

leaf_node::leaf_node(std::string name, values_type vals, std::string unit) : node(std::move(name)), values_(std::move(vals)), unit_(std::move(unit)) {}

leaf_node &leaf_node::set_scalar(const bool scalar) {
  scalar_ = scalar;
  return *this;
}

leaf_node &leaf_node::set_rates(values_type rates) {
  rates_ = std::move(rates);
  return *this;
}

void leaf_node::resolve(const walk_context &ctx, values_type &out, std::string &unit_out) const {
  const bool measured = ctx.opts.delta && !rates_.empty();
  out = measured ? rates_ : values_;
  // An explicit `unit` replaces the node's own, which also takes it out of the
  // set adjust_scale will rescale - so `-U` disables `-u`, as in NCPA.
  unit_out = ctx.opts.unit.empty() ? unit_ : ctx.opts.unit;

  adjust_scale(out, ctx.opts.units, unit_out);

  if (ctx.opts.delta) {
    unit_out += "/s";
    if (!measured) {
      if (ctx.deltas != nullptr) {
        ctx.deltas->deltaize(ctx.accessor + "." + name() + ctx.remote_addr, out);
      } else {
        for (value &v : out) v = value::from_int(0);
      }
    }
  }

  aggregate_values(out, ctx.opts.aggregate);
}

json::value leaf_node::walk_body(const walk_context &ctx) const {
  values_type vals;
  std::string unit;
  resolve(ctx, vals, unit);

  const bool as_array = !scalar_ || vals.size() != 1 || aggregates(ctx.opts.aggregate);
  const json::value rendered = values_to_json(vals, as_array);
  if (unit.empty()) return rendered;

  json::array out;
  out.push_back(rendered);
  out.push_back(json::value(unit));
  return out;
}

check_result leaf_node::run_check(const walk_context &ctx, const render_options &ropts) const {
  values_type vals;
  std::string unit;
  resolve(ctx, vals, unit);

  render_options r = ropts;
  if (r.node_name.empty()) r.node_name = name();
  return render_check(vals, unit, ctx.opts, r);
}

parent_node &parent_node::add(const node_ptr &child) {
  if (child) children_.push_back(child);
  return *this;
}

json::value parent_node::walk_body(const walk_context &ctx) const {
  json::object out;
  // Siblings (disks, volumes) have leaves of the same names, so the delta
  // samples are kept by where in the walk a leaf is.
  walk_context below = ctx;
  below.accessor += "/" + name();
  for (const node_ptr &child : children_) {
    // One unreadable child must not take the whole subtree down with it: NCPA
    // substitutes an error string for that key and keeps walking, and a
    // dashboard polling /api depends on the rest still arriving.
    try {
      out[child->name()] = child->walk_body(below);
    } catch (const std::exception &e) {
      out[child->name()] = json::value(std::string("Error retrieving child: ") + e.what());
    }
  }
  return out;
}

node_ptr parent_node::find(const std::string &child) const {
  for (const node_ptr &c : children_) {
    if (c->name() == child) return c;
  }
  return {};
}

runnable_parent_node::runnable_parent_node(std::string name, std::string primary, std::string primary_unit)
    : parent_node(std::move(name)), primary_(std::move(primary)), primary_unit_(std::move(primary_unit)) {}

runnable_parent_node &runnable_parent_node::set_custom_output(std::string custom_output) {
  custom_output_ = std::move(custom_output);
  return *this;
}

runnable_parent_node &runnable_parent_node::set_include(std::vector<std::string> include) {
  include_ = std::move(include);
  return *this;
}

runnable_parent_node &runnable_parent_node::set_add_primary_to_perfdata(const bool add) {
  add_primary_to_perfdata_ = add;
  return *this;
}

check_result runnable_parent_node::run_check(const walk_context &ctx, const render_options &ropts) const {
  // The thresholds are for the primary value, so the siblings' perfdata does
  // not repeat them. NCPA does repeat them for a percentage of nothing (swap
  // on a host without any), and so does this.
  bool sibling_thresholds = false;
  if (primary_unit_ == "%") {
    if (const node_ptr total_node = find("total")) {
      if (const auto *leaf = dynamic_cast<const leaf_node *>(total_node.get())) {
        values_type vals;
        std::string unit;
        leaf->resolve(ctx, vals, unit);
        if (!vals.empty() && !vals[0].is_string) sibling_thresholds = vals[0].number == 0;
      }
    }
  }

  check_result primary_info;
  bool found_primary = false;
  std::vector<std::string> secondary_results;
  std::vector<std::string> secondary_perfdata;

  for (const node_ptr &child : children()) {
    if (!include_.empty() && std::find(include_.begin(), include_.end(), child->name()) == include_.end()) continue;

    if (child->name() == primary_) {
      render_options r;
      r.use_prefix = true;
      r.use_perfdata = false;
      r.primary = true;
      r.secondary_data = false;
      r.custom_output = custom_output_;
      r.node_name = child->name();
      primary_info = child->run_check(ctx, r);
      found_primary = true;
      if (add_primary_to_perfdata_ && !primary_info.perfdata.empty()) secondary_perfdata.push_back(primary_info.perfdata);
      continue;
    }

    render_options r;
    r.use_prefix = false;
    r.use_perfdata = false;
    r.primary = false;
    r.perfdata_thresholds = sibling_thresholds;
    r.secondary_data = true;
    r.node_name = child->name();
    const check_result res = child->run_check(ctx, r);
    if (!res.stdout_text.empty()) secondary_results.push_back(res.stdout_text);
    if (!res.perfdata.empty()) secondary_perfdata.push_back(res.perfdata);
  }

  if (!found_primary) {
    check_result result;
    result.returncode = 3;
    result.stdout_text = "UNKNOWN: Unable to run check on node without check method. Requested '" + name() + "' node.";
    return result;
  }

  const std::string secondary_stdout = "(" + boost::algorithm::join(secondary_results, ", ") + ")";
  boost::replace_all(primary_info.stdout_text, "{extra_data}", secondary_stdout);

  if (!secondary_perfdata.empty()) {
    std::string extra;
    // With a percentage primary the primary's perfdata only reaches the line
    // when the node opted in above - which NCPA does for memory/virtual and
    // nowhere else. The result is that a swap or disk check's thresholds do
    // not appear in its perfdata; reproduced deliberately, because a graph
    // built against the real agent expects exactly these labels.
    if (primary_unit_ != "%") extra += primary_info.perfdata + " ";
    extra += boost::algorithm::join(secondary_perfdata, " ");
    primary_info.stdout_text += " | " + extra;
  }
  primary_info.perfdata.clear();
  return primary_info;
}

node_ptr resolve(const node_ptr &root, const std::vector<std::string> &path, std::string &failed, std::vector<std::string> *seen) {
  node_ptr current = root;
  for (const std::string &segment : path) {
    const node_ptr next = current->find(segment);
    if (!next) {
      failed = segment;
      if (seen != nullptr) {
        if (const auto parent = std::dynamic_pointer_cast<parent_node>(current)) {
          for (const node_ptr &c : parent->children()) seen->push_back(c->name());
        }
      }
      return {};
    }
    if (seen != nullptr) seen->push_back(segment);
    current = next;
  }
  return current;
}

}  // namespace ncpa
