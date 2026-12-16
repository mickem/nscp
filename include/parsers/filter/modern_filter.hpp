// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <NSCAPI.h>

#include <boost/unordered_set.hpp>
#include <memory>
#include <nscapi/nscapi_helper.hpp>
#include <parsers/expression/expression.hpp>
#include <parsers/perfconfig/perfconfig.hpp>
#include <parsers/where/engine.hpp>
#include <parsers/where/engine_impl.hpp>
#include <parsers/where/regex_guard.hpp>
#include <set>
#include <str/xtos.hpp>
#include <string>

#ifdef WIN32
#pragma warning(push)
#pragma warning(disable : 4456)
#endif

namespace parsers {
namespace where {
template <class TObject>
struct generic_summary;
}
}  // namespace parsers

struct perf_writer_interface {
  virtual ~perf_writer_interface() = default;
  virtual void write(const parsers::where::performance_data &value) = 0;
};

namespace modern_filter {

template <class TFactory>
struct filter_text_renderer {
  typedef std::shared_ptr<parsers::where::error_handler_interface> error_handler;
  struct my_entry {
    parsers::simple_expression::entry origin;
    parsers::where::node_type node;
    explicit my_entry(const parsers::simple_expression::entry &origin) : origin(origin) {}
    my_entry(const my_entry &other) : origin(other.origin), node(other.node) {}
    my_entry &operator=(const my_entry &other) {
      origin = other.origin;
      node = other.node;
      return *this;
    }
  };

  typedef std::list<my_entry> entry_list;
  entry_list entries;
  // True for the renderers whose output a human reads (top/detail/ok/empty),
  // which is where the check's number format applies. The perf, unique and
  // hash renderers keep the plain rendering: their output is a label or a key,
  // and a decimal comma in either would travel straight into a metric store.
  bool human_numbers;
  filter_text_renderer() : human_numbers(false) {}

  void set_human_numbers(const bool human) { human_numbers = human; }
  bool empty() const { return entries.empty(); }
  bool parse(std::shared_ptr<TFactory> context, const std::string &str, const error_handler &error) {
    if (str.empty() || str == "none") return true;
    parsers::simple_expression::result_type keys;
    if (error->is_debug()) {
      error->log_debug("Parsing: " + str);
    }
    parsers::simple_expression expr;
    if (!expr.parse(str, keys)) {
      error->log_error("Failed to parse: " + str);
      return false;
    }
    for (const parsers::simple_expression::entry &e : keys) {
      my_entry my_e(e);
      if (e.is_variable) {
        std::string tag = e.name;
        // If the placeholder body contains `(`, treat it as a full
        // where-expression and route it through the where-parser. That's what
        // enables `%(format_bytes(value, 'MB'))` and similar function calls in
        // detail-syntax. Bare names continue to take the fast variable /
        // text-function lookup path so that `%(state_is_perfect)` (a registered
        // zero-arg function exposed as a name, not as `state_is_perfect()`)
        // keeps working.
        if (tag.find('(') != std::string::npos) {
          // Route placeholders containing parens through the where-grammar so
          // function calls work (e.g. `%(format_bytes(value, 'MB'))`). The
          // wrapper lives in nscp_where_filter.dll so module DLLs don't drag
          // in parser internals — they only see the exported entry point.
          my_e.node = parsers::where::parse_expression(context, tag);
          if (!my_e.node) {
            error->log_error("Invalid expression in placeholder: " + e.name);
            return false;
          }
        } else if (context->has_variable(tag)) {
          my_e.node = context->create_variable(tag, true);
        } else if (context->has_function(tag)) {
          my_e.node = context->create_text_function(tag);
        } else {
          error->log_error("Invalid variable: " + e.name);
          return false;
        }
      }
      entries.push_back(my_e);
    }
    return true;
  }
  std::string render(std::shared_ptr<TFactory> context) const {
    std::string ret;
    for (const my_entry &e : entries) {
      if (!e.origin.is_variable)
        ret += e.origin.name;
      else if (e.node->is_int())
        ret += str::xtos_non_sci(e.node->get_int_value(context));
      else if (e.node->is_float()) {
        const double value = e.node->get_float_value(context);
        ret += human_numbers ? str::render_number(value, context->get_number_format()) : str::xtos(value);
      } else
        ret += e.node->get_string_value(context);
    }
    return ret;
  }
};

template <class TFactory>
struct filter_hash_renderer {
  struct my_entry {
    std::string key;
    parsers::where::node_type node;
    my_entry(const std::string &key, const parsers::where::node_type &node) : key(key), node(node) {}
    my_entry(const my_entry &other) : key(other.key), node(other.node) {}
    my_entry &operator=(const my_entry &other) {
      key = other.key;
      node = other.node;
      return *this;
    }
  };

  typedef std::list<my_entry> entry_list;
  entry_list entries;
  filter_hash_renderer() {}

  bool empty() const { return entries.empty(); }
  bool parse(std::shared_ptr<TFactory> context) {
    for (const std::string &e : context->get_variables()) {
      my_entry my_e(e, context->create_variable(e, true));
      entries.push_back(my_e);
    }
    return true;
  }
  std::map<std::string, std::string> render(std::shared_ptr<TFactory> context) const {
    std::map<std::string, std::string> ret;
    for (const my_entry &e : entries) {
      if (e.node->is_int())
        ret[e.key] = str::xtos_non_sci(e.node->get_int_value(context));
      else if (e.node->is_float())
        ret[e.key] = str::xtos(e.node->get_float_value(context));
      else
        ret[e.key] = e.node->get_string_value(context);
    }
    return ret;
  }
};

template <class TFactory>
struct perf_config_parser {
  typedef std::map<std::string, std::string> values_type;
  struct config_entry {
    std::string key;
    values_type values;
    config_entry() {}
    config_entry(const std::string &key, const std::vector<parsers::perfconfig::perf_option> &ops) : key(key) {
      for (const parsers::perfconfig::perf_option &op : ops) {
        values[op.key] = op.value;
      }
    }
  };

  typedef std::list<config_entry> entry_list;
  typedef std::shared_ptr<parsers::where::error_handler_interface> error_handler;
  entry_list entries;
  std::list<std::string> extra_perf;
  perf_config_parser() {}

  bool parse(std::shared_ptr<TFactory> context, const std::string &str, const error_handler &error) {
    if (str.empty() || str == "none") return true;
    parsers::perfconfig::result_type keys;
    parsers::perfconfig parser;
    if (!parser.parse(str, keys)) {
      error->log_error("Failed to parse: " + str);
      return false;
    }
    for (const parsers::perfconfig::perf_rule &r : keys) {
      if (r.name == "extra") {
        for (const parsers::perfconfig::perf_option &o : r.options) {
          extra_perf.push_back(o.key);
        }
      } else {
        std::map<std::string, std::string> options;
        for (const parsers::perfconfig::perf_option &o : r.options) {
          options[o.key] = o.value;
        }
        context->add_perf_config(r.name, options);
      }
    }
    return true;
  }
  boost::optional<values_type> lookup(std::string key) {
    for (const config_entry &e : entries) {
      if (e.key == key) return e.values;
    }
    return boost::optional<values_type>();
  }
  std::list<std::string> get_extra_perf() const { return extra_perf; }
};

struct match_result {
  bool matched_filter;
  bool matched_bound;
  bool is_done_;

  match_result() : matched_filter(false), matched_bound(false), is_done_(false) {}

  match_result(bool matched_filter, bool matched_bound) : matched_filter(matched_filter), matched_bound(matched_bound), is_done_(false) {}

  match_result(const match_result &other) = default;

  match_result &operator=(const match_result &other) = default;

  void append(const match_result &other) {
    matched_filter |= other.matched_filter;
    matched_bound |= other.matched_bound;
    is_done_ |= other.is_done_;
  }
};

class error_handler_impl : public parsers::where::error_handler_interface {
  std::string error;
  bool debug_;
  // How many errors have been logged, so a caller can tell the ones raised in
  // a stretch of work (evaluating the records) from the ones before it.
  std::size_t error_count_;
  error_handler_impl() : debug_(false), error_count_(0) {}

 public:
  explicit error_handler_impl(const bool debug) : debug_(debug), error_count_(0) {}
  void log_error(std::string error) override;
  // Logs the evaluated tree (debug log only) but keeps, as get_errors(), the
  // error with the expression as written: that is what reaches a check's
  // output, so it must not carry the record's values.
  void log_evaluation_error(const std::string &error, const std::string &expression, const std::string &evaluated) override;
  void log_warning(std::string error) override;
  void log_debug(std::string error) override;
  bool is_debug() const override;
  void set_debug(bool debug_) override;
  bool has_errors() const;
  std::string get_errors() const;
  std::size_t error_count() const { return error_count_; }
};

template <class TObject, class TFactory>
struct modern_filters {
  typedef std::shared_ptr<error_handler_impl> error_type;
  typedef std::shared_ptr<parsers::where::engine> filter_engine;
  typedef parsers::where::performance_collector::boundaries_type boundaries_type;
  typedef std::shared_ptr<TObject> object_type;

  filter_text_renderer<TFactory> renderer_top;
  filter_text_renderer<TFactory> renderer_detail;
  filter_hash_renderer<TFactory> renderer_hash;
  filter_text_renderer<TFactory> renderer_perf;
  filter_text_renderer<TFactory> renderer_unique;
  filter_text_renderer<TFactory> renderer_ok;
  filter_text_renderer<TFactory> renderer_empty;
  filter_engine engine_filter;
  filter_engine engine_warn;
  filter_engine engine_crit;
  filter_engine engine_ok;
  perf_config_parser<TFactory> perf_config;
  parsers::where::generic_summary<object_type> summary;
  boost::unordered_set<std::string> unique_index;
  bool has_matched;
  typedef std::map<std::string, std::string> hash_type;
  typedef std::list<hash_type> hash_list_type;
  hash_list_type records_;
  std::shared_ptr<TFactory> context;
  bool fetch_hash_;
  bool has_unique_index;
  error_type error_handler_;

  // Errors raised while the records were evaluated or the message rendered: a
  // converter refusing a unit (`load > 5k`), a keyword with no value to give
  // (`loss` with nothing sent), a regular expression refused by the budget or
  // the subject limit. Each of them hands back *some* value and the engine
  // carries on, so the verdict that follows is not one the operator asked for.
  // Setup errors (parsing, binding, perf registration) are not counted, nor
  // the missing object the no-row force-evaluation runs without (a warning,
  // by design) - see evaluation_scope. cli_helper::post_process turns these
  // into UNKNOWN.
  std::size_t evaluation_error_count_ = 0;
  std::string evaluation_error_;
  // The first error a threshold raised, preferred over evaluation_error_ (the
  // last one logged), which can come from rendering the record's performance
  // data before its deferred thresholds ran.
  std::string threshold_error_;

  std::size_t logged_error_count() const { return error_handler_ ? error_handler_->error_count() : 0; }

  // Counts the errors logged while it is alive as evaluation errors.
  struct evaluation_scope {
    modern_filters &owner;
    const std::size_t before;
    explicit evaluation_scope(modern_filters &owner) : owner(owner), before(owner.logged_error_count()) {}
    ~evaluation_scope() {
      const std::size_t after = owner.logged_error_count();
      if (after <= before) return;
      owner.evaluation_error_count_ += after - before;
      owner.evaluation_error_ = owner.error_handler_->get_errors();
    }
    evaluation_scope(const evaluation_scope &) = delete;
    evaluation_scope &operator=(const evaluation_scope &) = delete;
  };

  bool has_evaluation_errors() const { return evaluation_error_count_ > 0; }

  // One expression evaluated against the current record. `failed` when it
  // logged an error while it ran: the value it compared was a substitute (the
  // number without its unit, false for a refused regular expression), so the
  // record gets no verdict from it - neither a match nor a non-match.
  enum class verdict { no, yes, failed };
  verdict evaluate(const filter_engine &engine, const bool expect_object) {
    if (!engine) return verdict::no;
    const std::size_t before = logged_error_count();
    const bool matched = engine->match(context, expect_object);
    if (logged_error_count() > before) {
      // The first threshold that failed is the one the check reports:
      // critical is tried before warning on a record. Kept as it happens, as
      // a scope only sees the last error logged in it.
      if (threshold_error_.empty()) threshold_error_ = error_handler_->get_errors();
      return verdict::failed;
    }
    return matched ? verdict::yes : verdict::no;
  }
  // The last evaluation error: the error and the expression as written,
  // never the record's values.
  std::string get_evaluation_error() const { return threshold_error_.empty() ? evaluation_error_ : threshold_error_; }

  // What a check reports when its evaluation failed: one line, bounded. The
  // error text can still quote something from the data - a getter's
  // exception, a path - so it is capped well inside an NRPE payload.
  static constexpr std::size_t max_failure_detail = 400;
  std::string get_evaluation_failure() const {
    std::string detail = get_evaluation_error();
    for (char &c : detail) {
      if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    }
    if (detail.size() > max_failure_detail) {
      std::size_t cut = max_failure_detail;
      // Do not split a UTF-8 sequence: back off over continuation bytes.
      while (cut > 0 && (static_cast<unsigned char>(detail[cut]) & 0xC0) == 0x80) --cut;
      detail = detail.substr(0, cut) + "...";
    }
    return "Filter evaluation failed: " + detail;
  }
  // A verdict the records that did evaluate reached, with the failure beside
  // it: a WARNING or CRITICAL found on other records is kept, not replaced.
  std::string with_evaluation_failure(const std::string &message) const {
    if (message.empty()) return get_evaluation_failure();
    return message + " (" + get_evaluation_failure() + ")";
  }

  struct perf_entry {
    std::string label;
    parsers::where::node_type current_value;
    parsers::where::node_type crit_value;
    parsers::where::node_type warn_value;
    parsers::where::node_type maximum_value;
    parsers::where::node_type minimum_value;
  };

  parsers::where::perf_list_type performance_instance_data;

  typedef std::map<std::string, perf_entry> leaf_performance_entry_type;
  leaf_performance_entry_type leaf_performance_data;

  // Appends one variable's perfdata for the current row.
  //
  // Two variables must never emit the same label: Icinga keeps both entries,
  // but anything that keys a time series by label - Graphite's metric path,
  // InfluxDB's tag set - stores them as the same series with the same
  // timestamp, so one silently overwrites the other (#1392). That is a
  // registration bug: every generator needs a prefix or suffix of its own, so
  // the label a keyword is graphed under is fixed and a graph template can
  // rely on it. Renaming here instead would make the label depend on which
  // other keywords the query happens to mention.
  //
  // Nothing is rewritten, then; a collision is only reported, and only in
  // debug, where whoever is looking at the check can act on it.
  void append_row_performance_data(parsers::where::perf_list_type &perf, const std::string &variable, std::set<std::string> &used_labels) {
    for (const parsers::where::performance_data &data : perf) {
      if (!used_labels.insert(data.alias).second && should_log_debug()) {
        log_debug("Two metrics share the performance data label '" + data.alias + "' on this row (" + variable +
                  " is one of them); only one of them will survive in a store that keys by label.");
      }
    }
    performance_instance_data.insert(performance_instance_data.end(), perf.begin(), perf.end());
  }

  // A deferred record represents a row that passed the top-level filter but
  // whose warn/crit verdict has been postponed to match_post(). Deferring
  // ensures summary variables such as `count` see their final post-iteration
  // values when the warn/crit expressions are evaluated, instead of the
  // running-total values they would see during the per-row pass (which caused
  // bugs like `crit=count<5` firing on the first row even when the final
  // count is 5; issues #97, #159, #291, #486 - and more importantly mixed
  // expressions like `crit=state='hung' OR count<2`).
  struct deferred_record {
    object_type record;
    std::string current;
    bool second_unique_match;
  };
  std::list<deferred_record> deferred_records_;

  modern_filters() : has_matched(false), context(new TFactory()), fetch_hash_(false), has_unique_index(false) { context->set_summary(&summary); }

  // Route the floats of the human readable templates through the number format
  // set on the context. Off by default so an unconfigured check renders byte
  // for byte what it always did.
  void set_human_number_format(const bool human) {
    renderer_top.set_human_numbers(human);
    renderer_detail.set_human_numbers(human);
    renderer_ok.set_human_numbers(human);
    renderer_empty.set_human_numbers(human);
  }

  std::map<std::string, std::string> get_filter_syntax() const {
    std::map<std::string, std::string> ret;
    std::map<std::string, std::string> m1 = summary.get_filter_syntax();
    std::map<std::string, std::string> m2 = context->get_filter_syntax();
    ret.insert(m1.begin(), m1.end());
    ret.insert(m2.begin(), m2.end());
    return ret;
  }
  bool build_index(const std::string &unique, std::string &global_error) {
    if (!renderer_unique.parse(context, unique, error_handler_)) {
      global_error = "Invalid unique-syntax: " + unique;
      return false;
    }
    has_unique_index = true;
    return true;
  }
  bool build_syntax(const bool debug, const std::string &top, const std::string &detail, const std::string &perf, const std::string &perf_config_data,
                    const std::string &ok_syntax, const std::string &empty_syntax) {
    if (debug) set_debug(true);
    // The message templates are NOT escape-decoded: existing configurations
    // contain literal backslashes (Windows paths such as C:\temp, regexes in
    // embedded expressions) that \t/\n decoding would silently corrupt. To
    // break the line before the first list item, reference the decoded
    // list-separator as %(sep) in the template instead (issue #1370).
    //
    // The summary-level templates (top/ok/empty) render with no record
    // attached, so summary keywords (%(status), %(list), ...) take precedence
    // over same-named record variables there; the per-record templates
    // (detail/perf) keep record-first lookup.
    context->set_prefer_summary(true);
    const bool summary_templates_ok = renderer_top.parse(context, top, get_error_handler(debug)) &&
                                      renderer_ok.parse(context, ok_syntax, get_error_handler(debug)) &&
                                      renderer_empty.parse(context, empty_syntax, get_error_handler(debug));
    context->set_prefer_summary(false);
    if (!summary_templates_ok) {
      return false;
    }
    if (!renderer_detail.parse(context, detail, get_error_handler(debug))) {
      return false;
    }
    if (!renderer_perf.parse(context, perf, get_error_handler(debug))) {
      return false;
    }
    if (!perf_config.parse(context, perf_config_data, get_error_handler(debug))) {
      return false;
    }
    renderer_hash.entries.clear();
    if (fetch_hash_) renderer_hash.parse(context);
    return true;
  }
  bool build_engines(const bool debug, const std::string &filter, const std::string &ok, const std::string &warn, const std::string &crit) {
    std::vector<std::string> filter_;
    if (!filter.empty()) filter_.push_back(filter);
    std::vector<std::string> ok_;
    if (!ok.empty()) ok_.push_back(ok);
    std::vector<std::string> warn_;
    if (!warn.empty()) warn_.push_back(warn);
    std::vector<std::string> crit_;
    if (!crit.empty()) crit_.push_back(crit);
    return build_engines(debug, filter_, ok_, warn_, crit_);
  }

  // A function that fails while a template is rendered - a misspelled unit in
  // format_bytes, say - reports through the evaluation context, and nothing
  // used to read that on the rendering path: the placeholder simply came out
  // empty and left the operator guessing. Drain it into the error handler the
  // checks already report through (#1428). The engines clear the context after
  // logging their own errors, so nothing is reported twice.
  void drain_render_errors() {
    if (!context->has_error()) return;
    if (error_handler_) error_handler_->log_error(context->get_error());
    context->clear();
  }

  error_type get_error_handler(bool debug) {
    if (!error_handler_) {
      error_handler_.reset(new error_handler_impl(debug));
    }
    if (debug) set_debug(true);
    return error_handler_;
  }

  bool build_engines(const bool debug, const std::vector<std::string> &filter, const std::vector<std::string> &ok, const std::vector<std::string> &warn,
                     const std::vector<std::string> &crit) {
    if (!filter.empty()) engine_filter.reset(new parsers::where::engine(filter, get_error_handler(debug)));
    if (!ok.empty()) engine_ok.reset(new parsers::where::engine(ok, get_error_handler(debug)));
    if (!warn.empty()) engine_warn.reset(new parsers::where::engine(warn, get_error_handler(debug)));
    if (!crit.empty()) engine_crit.reset(new parsers::where::engine(crit, get_error_handler(debug)));

    if (engine_warn) engine_warn->enabled_performance_collection();
    if (engine_crit) engine_crit->enabled_performance_collection();
    return true;
  }

  bool validate(std::string &error) {
    if (engine_filter.get() && !engine_filter->validate(context)) {
      error = "Filter expression is not valid: " + engine_filter->to_string();
      return false;
    }
    if (engine_warn && !engine_warn->validate(context)) {
      error = "Warning expression is not valid: " + engine_warn->to_string();
      return false;
    }
    if (engine_warn) {
      for (const boundaries_type::value_type &v : engine_warn->fetch_performance_data()) {
        register_leaf_performance_data(v.second, false);
      }
    }
    if (engine_crit && !engine_crit->validate(context)) {
      error = "Critical expression is not valid:" + engine_crit->to_string();
      return false;
    }
    if (engine_crit) {
      for (const boundaries_type::value_type &v : engine_crit->fetch_performance_data()) {
        register_leaf_performance_data(v.second, true);
      }
    }
    if (engine_ok && !engine_ok->validate(context)) {
      error = "Ok expression is not valid: " + engine_ok->to_string();
      return false;
    }
    for (const std::string &p : perf_config.get_extra_perf()) {
      add_manual_perf(p);
    }
    return true;
  }
  void set_debug(bool debug) { context->enable_debug(debug); }
  bool has_errors() const {
    if (error_handler_) return error_handler_->has_errors();
    return false;
  }
  std::string get_errors() const {
    if (error_handler_) return error_handler_->get_errors();
    return "unknown";
  }
  bool should_log_debug() const { return error_handler_ && error_handler_->is_debug(); }
  void log_debug(const std::string &str) const {
    if (error_handler_) {
      error_handler_->log_debug(str);
    }
  }

  void register_leaf_performance_data(const parsers::where::performance_node &node, const bool is_crit) {
    if (!context->has_variable(node.variable)) {
      error_handler_->log_error("Failed to register for performance data");
      return;
    }
    typename leaf_performance_entry_type::iterator it = leaf_performance_data.find(node.variable);
    if (it != leaf_performance_data.end()) {
      if (is_crit)
        it->second.crit_value = node.value;
      else
        it->second.warn_value = node.value;
    } else {
      perf_entry entry;
      entry.current_value = context->create_variable(node.variable, false);
      entry.label = node.variable;
      if (is_crit)
        entry.crit_value = node.value;
      else
        entry.warn_value = node.value;
      leaf_performance_data[node.variable] = entry;
    }
  }
  void add_manual_perf(std::string key) {
    if (!context->has_variable(key)) {
      error_handler_->log_error("Failed to register for performance data");
      return;
    }
    // Threshold-derived entries carry warn/crit values; don't clobber them.
    if (leaf_performance_data.find(key) != leaf_performance_data.end()) return;
    perf_entry entry;
    entry.current_value = context->create_variable(key, false);
    entry.label = key;
    leaf_performance_data[key] = entry;
  }

  bool has_filter() const { return engine_filter.get(); }
  void fetch_hash(const bool fetch_hash) {
    fetch_hash_ = fetch_hash;
    // Hash output needs every keyword. Ordinary checks must only bind the
    // requested keywords so collectors can avoid fetching unused data.
    // Real-time checks may enable hash output after building their syntax.
    if (fetch_hash_ && renderer_hash.empty()) renderer_hash.parse(context);
  }
  void start_match() {
    // One check, one regex budget. Opened here so a filter that backtracks
    // pathologically costs this check its budget and no more: the next check on
    // this thread starts clean. See parsers/where/regex_guard.hpp.
    parsers::where::reset_regex_budget();
    summary.returnCode = NSCAPI::query_return_codes::returnOK;
    has_matched = false;
    summary.reset();
    records_.clear();
    deferred_records_.clear();
    evaluation_error_count_ = 0;
    evaluation_error_.clear();
    threshold_error_.clear();
  }
  match_result match(object_type record) {
    const evaluation_scope scope(*this);
    context->set_object(record);
    auto debug = context->debug_enabled();
    if (debug) {
      context->debug(parsers::where::object_match::none);
    }
    bool matched_filter = false;
    // done should be set if we want to bail out after the first hit!
    // I.e. mode==first (mode==all)
    summary.count();
    // A record the filter could not evaluate is not matched: it is reported
    // (as an evaluation error) rather than kept or dropped on a substitute.
    if (!engine_filter.get() || evaluate(engine_filter, true) == verdict::yes) {
      if (debug) {
        context->debug(parsers::where::object_match::match);
      }
      matched_filter = true;
      if (fetch_hash_) {
        records_.push_back(renderer_hash.render(context));
      }
      std::string current = renderer_detail.render(context);
      std::string perf_alias = renderer_perf.render(context);
      drain_render_errors();
      bool second_unique_match = false;
      if (has_unique_index) {
        std::string tmp = renderer_unique.render(context);
        second_unique_match = unique_index.find(tmp) != unique_index.end();
        if (!second_unique_match) unique_index.emplace(tmp);
      }

      // An empty perf-syntax (or perf-syntax=none) is the documented way
      // to suppress per-row performance data; without this guard the loop
      // below still emits one perf entry per matched row but with an
      // empty alias, producing output like ''=4;0;1 ''=4;0;1 ... (#681).
      if (!renderer_perf.empty()) {
        std::set<std::string> used_labels;
        for (const typename leaf_performance_entry_type::value_type &entry : leaf_performance_data) {
          parsers::where::perf_list_type perf = entry.second.current_value->get_performance_data(
              context, perf_alias, entry.second.warn_value, entry.second.crit_value, entry.second.minimum_value, entry.second.maximum_value);
          if (perf.size() > 0) append_row_performance_data(perf, entry.first, used_labels);
        }
      }
      if (second_unique_match)
        summary.matched_unique();
      else
        summary.matched(current);
      // Defer the warn/crit/ok evaluation for this row to match_post() so
      // that summary variables like `count` reflect their final
      // post-iteration values rather than running totals. This is essential
      // for mixed expressions such as `crit=state='hung' OR count<5` and
      // also makes pure-summary expressions consistent in their semantics.
      deferred_records_.push_back(deferred_record{record, current, second_unique_match});
    }
    return match_result(matched_filter, false);
  }

  // Whether `engine` keeps `record`: an engine built over this filter's
  // context, beside its own (total_row's filter as it was written). Nothing is
  // reported or counted for the record, but an error raised here is an
  // evaluation error like any other, so the check answers UNKNOWN instead of
  // on a record that was silently left out. An expression that reads no
  // keyword of the record (`1 = 1`) is evaluated too: it says the same for
  // every record.
  bool keeps(const filter_engine &engine, object_type record) {
    const evaluation_scope scope(*this);
    context->set_object(record);
    return evaluate(engine, true) == verdict::yes || evaluate(engine, false) == verdict::yes;
  }

  // Evaluate the warn/crit/ok engines against the deferred records. At this
  // point summary variables (count, total, ok_count, ...) have their final
  // post-iteration values, so per-row evaluations of mixed expressions see a
  // stable summary state.
  void evaluate_deferred_records() {
    if (deferred_records_.empty()) return;
    const evaluation_scope scope(*this);
    auto debug = context->debug_enabled();
    bool any_bound = false;
    for (const deferred_record &d : deferred_records_) {
      context->set_object(d.record);
      if (debug) {
        context->debug(parsers::where::object_match::match);
      }
      // A threshold that failed on this record decides nothing: it is not
      // escalated on a substituted value. The record is still tested against
      // the thresholds below it - a failed critical leaves a warning that
      // holds standing, with the failure beside it - but it is never listed
      // as ok, since the failed threshold might have caught it.
      const verdict crit = evaluate(engine_crit, true);
      if (crit == verdict::yes) {
        if (debug) {
          context->debug(parsers::where::object_match::critical);
        }
        if (d.second_unique_match)
          summary.matched_crit_unique();
        else
          summary.matched_crit(d.current);
        nscapi::plugin_helper::escalteReturnCodeToCRIT(summary.returnCode);
        any_bound = true;
        continue;
      }
      const verdict warn = evaluate(engine_warn, true);
      if (warn == verdict::yes) {
        if (debug) {
          context->debug(parsers::where::object_match::warning);
        }
        if (d.second_unique_match)
          summary.matched_warn_unique();
        else
          summary.matched_warn(d.current);
        nscapi::plugin_helper::escalteReturnCodeToWARN(summary.returnCode);
        any_bound = true;
        continue;
      }
      if (crit == verdict::failed || warn == verdict::failed) continue;
      const verdict ok = evaluate(engine_ok, true);
      if (ok == verdict::failed) continue;
      if (ok == verdict::yes) {
        if (debug) {
          context->debug(parsers::where::object_match::ok);
        }
        any_bound = true;
      }
      if (d.second_unique_match)
        summary.matched_ok_unique();
      else
        summary.matched_ok(d.current);
    }
    if (any_bound) {
      has_matched = true;
    }
    deferred_records_.clear();
  }

  bool match_post() {
    // Evaluate any rows that were deferred from match() now that summary
    // counters are stable.
    evaluate_deferred_records();
    context->remove_object();
    bool matched = summary.has_matched();
    if (!renderer_perf.empty()) {
      // The object was just removed from the context, so only summary_*
      // nodes emit on this path and they ignore the alias (they use their
      // own variable name). An empty alias is the honest value.
      std::set<std::string> used_labels;
      for (const typename leaf_performance_entry_type::value_type &entry : leaf_performance_data) {
        parsers::where::perf_list_type perf = entry.second.current_value->get_performance_data(context, "", entry.second.warn_value, entry.second.crit_value,
                                                                                               entry.second.minimum_value, entry.second.maximum_value);
        if (perf.size() > 0) append_row_performance_data(perf, entry.first, used_labels);
      }
    }
    // When the iteration produced no matched rows the warn/crit expressions
    // have never been evaluated. The default expect_object=false path below
    // only evaluates filters whose AST does not require an object - that
    // covers pure summary expressions like `count=0` but skips mixed
    // expressions such as `state='stopped' OR count=0` (issues #74, #494,
    // #200, #283). When no rows matched, additionally force-evaluate the
    // engines: object-bound vars resolve to a default value so the summary
    // part still drives the verdict.
    //
    // Force-eval can also produce *unsure* verdicts when an object-bound
    // subterm could not fully resolve (e.g. `state IN ('hung','stopped')`
    // with no current object). In that case we surface UNKNOWN rather than
    // silently falling through to OK or to a misleading sure verdict — the
    // user's expression depended on data that wasn't available, and they
    // need to know about it so they can fix the filter.
    const bool no_rows = !summary.has_matched();
    bool force_unsure_seen = false;
    auto force_sure_true = [&](filter_engine &engine) -> bool {
      if (!engine || !no_rows) return false;
      // The lack of an object is what this path is for, and it only warns.
      // An error is something else - a unit the keyword does not take on a
      // summary keyword (`count < 5k`) - and the value it compared was a
      // substitute: counted like any other evaluation failure, no verdict.
      const evaluation_scope scope(*this);
      const std::size_t before = logged_error_count();
      const parsers::where::force_match_result r = engine->match_force(context);
      if (logged_error_count() > before) {
        if (threshold_error_.empty()) threshold_error_ = error_handler_->get_errors();
        return false;
      }
      if (r.is_unsure) force_unsure_seen = true;
      return r.matched && !r.is_unsure;
    };
    // A summary-only expression (`count > 5k`) is evaluated right here, once,
    // and fails the same way a per-record one does. One that failed here is
    // not handed to the force-evaluation as well: it would only come back
    // with a verdict on the very substitute that failed (`count < 5k` read as
    // `count < 5`, CRITICAL with no rows).
    auto summary_verdict = [&](filter_engine &engine) -> verdict {
      const evaluation_scope scope(*this);
      return evaluate(engine, false);
    };
    auto summary_match = [&](filter_engine &engine) -> bool { return summary_verdict(engine) == verdict::yes; };
    auto summary_or_force = [&](filter_engine &engine) -> bool {
      const verdict v = summary_verdict(engine);
      if (v == verdict::yes) return true;
      if (v == verdict::failed) return false;
      return force_sure_true(engine);
    };
    if (engine_crit && summary_or_force(engine_crit)) {
      nscapi::plugin_helper::escalteReturnCodeToCRIT(summary.returnCode);
      summary.move_hits_crit();
      matched = true;
    } else if (engine_warn && summary_or_force(engine_warn)) {
      nscapi::plugin_helper::escalteReturnCodeToWARN(summary.returnCode);
      summary.move_hits_warn();
      matched = true;
    } else if (engine_ok && summary_match(engine_ok)) {
      // TODO: Unsure of this, should this not re-set matched?
      // What is matched for?
      matched = true;
    } else if (force_unsure_seen) {
      // No sure verdict could be reached but force-evaluate produced an
      // unsure result — surface UNKNOWN. UNKNOWN here promotes returnCode
      // only from OK (CRIT/WARN already-set are kept by escalateReturnCodeToUNKNOWN).
      nscapi::plugin_helper::escalateReturnCodeToUNKNOWN(summary.returnCode);
    }
    return matched;
  }

  void end_match() {
    context->remove_object();
    if (renderer_perf.empty()) return;
    // Same no-object path as match_post(): alias is ignored.
    for (const typename leaf_performance_entry_type::value_type &entry : leaf_performance_data) {
      parsers::where::perf_list_type perf = entry.second.current_value->get_performance_data(context, "", entry.second.warn_value, entry.second.crit_value,
                                                                                             entry.second.minimum_value, entry.second.maximum_value);
      if (perf.size() > 0) performance_instance_data.insert(performance_instance_data.end(), perf.begin(), perf.end());
    }
  }
  void fetch_perf(perf_writer_interface *writer) const {
    for (const parsers::where::perf_list_type::value_type &entry : performance_instance_data) {
      writer->write(entry);
    }
  }
  std::string get_message() {
    const evaluation_scope scope(*this);
    std::string message;
    if (!summary.has_matched() && !renderer_empty.empty())
      message = renderer_empty.render(context);
    else if (summary.returnCode == NSCAPI::query_return_codes::returnOK && !renderer_ok.empty())
      message = renderer_ok.render(context);
    else
      message = renderer_top.render(context);
    drain_render_errors();
    return message;
  }
};
}  // namespace modern_filter
#ifdef WIN32
#pragma warning(pop)
#endif
