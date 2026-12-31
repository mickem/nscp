// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/json.hpp>
#include <memory>
#include <string>
#include <vector>

#include "ncpa_check.hpp"

// The node half of the NCPA bridge: the tree `/api/<path>` walks, how a path
// resolves to a node, and how a node renders itself as JSON or runs as a check.
//
// It is a transcription of the node model in NCPA's agent/listener/nodes.py.
// Nothing here dispatches an NSClient++ query or reads a fact: a tree is built
// from plain values by ncpa_nodes (the `plugins` node is not part of it; the
// controller answers that one). That keeps the whole file
// unit-testable without a core.
namespace ncpa {

class node;
typedef std::shared_ptr<node> node_ptr;

// Everything a walk or a check needs beyond the tree itself.
struct walk_context {
  request_options opts;
  // Where `delta` keeps its previous samples. May be null, in which case a
  // delta request reports zero.
  delta_store *deltas = nullptr;
  // The API path being served, which (with the peer address) keys the delta
  // samples, as NCPA keys its pickle files. A walk adds the nodes it goes
  // through.
  std::string accessor;
  std::string remote_addr;
};

class node {
 public:
  explicit node(std::string name) : name_(std::move(name)) {}
  virtual ~node() = default;

  const std::string &name() const { return name_; }

  // The JSON under this node's own key. `{ "<name>": <this> }` is what the API
  // answers, which walk() below composes.
  virtual boost::json::value walk_body(const walk_context &ctx) const = 0;
  boost::json::object walk(const walk_context &ctx) const;

  // Run this node as a check. `ropts` carries the parent-child rendering flags;
  // a top-level check passes the defaults.
  virtual check_result run_check(const walk_context &ctx, const render_options &ropts) const;

  // The named child, or a null pointer. A leaf never has one.
  virtual node_ptr find(const std::string &child) const;

 private:
  std::string name_;
};

// A leaf: one or more values and a unit.
class leaf_node : public node {
 public:
  leaf_node(std::string name, values_type vals, std::string unit);

  // True when the JSON renders the single value on its own rather than as a
  // one-element array. NCPA's leaves differ here - `memory/virtual/total`
  // answers `[8589934592, "B"]` while `cpu/percent` answers `[[1.0, 2.0], "%"]`
  // - because its methods return whichever Python type was handy, and the XI
  // wizard reads the result. Defaults to true for a single value.
  leaf_node &set_scalar(bool scalar);
  // The per-second rates of the values, for a counter the agent's collector
  // also measures the rate of. `delta` then shows these rather than the
  // difference to the last request, so the first one has a value too and a
  // threshold can be judged by the check that measured it.
  leaf_node &set_rates(values_type rates);

  boost::json::value walk_body(const walk_context &ctx) const override;
  check_result run_check(const walk_context &ctx, const render_options &ropts) const override;

  // The values after `unit`, `units`, `delta` and `aggregate` have been
  // applied - what both the walk and the check see. Exposed because a
  // RunnableParentNode reads its `total` child this way to decide whether its
  // children's perfdata carries thresholds.
  void resolve(const walk_context &ctx, values_type &out, std::string &unit_out) const;

 private:
  values_type values_;
  std::string unit_;
  values_type rates_;
  bool scalar_ = true;
};

// A node with children and no check of its own: walking it walks everything
// below, and checking it is UNKNOWN.
class parent_node : public node {
 public:
  explicit parent_node(std::string name) : node(std::move(name)) {}

  // Children keep insertion order, which is the order they appear in the JSON
  // and the order a RunnableParentNode renders them in.
  parent_node &add(const node_ptr &child);
  const std::vector<node_ptr> &children() const { return children_; }

  boost::json::value walk_body(const walk_context &ctx) const override;
  node_ptr find(const std::string &child) const override;

 private:
  std::vector<node_ptr> children_;
};

// A parent that is also checkable: one child is the primary value the check
// alerts on, and the others are folded into the line as "(Total: 8.00 GiB,
// ...)". memory/virtual, memory/swap, a disk mount point and an interface are
// all of this shape, and they are what `check_ncpa -M memory/virtual` hits.
class runnable_parent_node : public parent_node {
 public:
  runnable_parent_node(std::string name, std::string primary, std::string primary_unit);

  runnable_parent_node &set_custom_output(std::string custom_output);
  // Restrict which children take part in the check. Empty means all of them.
  // (They all still appear in a walk.)
  runnable_parent_node &set_include(std::vector<std::string> include);
  // Whether the primary child's own perfdata joins the line. NCPA sets this on
  // memory/virtual only; on every other node of this shape a percentage
  // primary's perfdata - the one carrying the thresholds - is dropped. See
  // https://github.com/NagiosEnterprises/ncpa/issues/783.
  runnable_parent_node &set_add_primary_to_perfdata(bool add);

  check_result run_check(const walk_context &ctx, const render_options &ropts) const override;

 private:
  std::string primary_;
  std::string primary_unit_;
  std::string custom_output_;
  std::vector<std::string> include_;
  bool add_primary_to_perfdata_ = false;
};

// Walk `path` down from `root`. Returns the node, or a null pointer when a
// segment names no child; `failed` is then that segment, for the missing-node
// answer (ncpa::missing_node_body). `seen`, when given, collects the names
// NCPA's valid_nodes holds for the hint in that answer: each segment found,
// then every child of the node the failed one was looked for in.
node_ptr resolve(const node_ptr &root, const std::vector<std::string> &path, std::string &failed, std::vector<std::string> *seen = nullptr);

}  // namespace ncpa
