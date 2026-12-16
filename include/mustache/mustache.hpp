// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// A Mustache template engine (https://mustache.github.io/mustache.5.html):
// logic-less templates over a tree of values. Used where an operator writes
// the text the agent sends - a mail body, a webhook payload - and a list of
// %placeholders% is not enough, because the data has rows in it.
//
//   {{name}}              the value, escaped (see options::escape)
//   {{{name}}} {{&name}}  the value, as it is
//   {{#name}}..{{/name}}  section: once per item of a list, or once when the
//                         value is set
//   {{^name}}..{{/name}}  inverted section: only when the value is not set
//   {{.}}                 the item the enclosing section is on
//   {{a.b}}               a member of a member
//   {{! text }}           comment
//   {{> name}}            partial, resolved through options::partial
//   {{=<% %>=}}           change the delimiters
//
// Conformance is checked against the upstream specification's own cases
// (include/mustache/spec/, run by mustache_spec_test.cpp). Lambdas,
// inheritance and dynamic names - the optional modules of the spec - are not
// implemented: a template here is data an operator edits, not a program.
//
// One deliberate difference from the Ruby reference: an empty string is not
// "set". `{{#previous}}Was {{previous}}{{/previous}}` has to print nothing
// when there was no previous state, and the document a template is rendered
// against uses "" for "nothing to say". The JavaScript implementation agrees.
//
// Header-only and free of everything but the standard library, so a module
// uses it by including it.

#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mustache {

struct error : std::runtime_error {
  explicit error(const std::string &what) : std::runtime_error(what) {}
};

// What a template is rendered against. A number is held as the text it
// prints as: a template can print a value or ask whether it is set, never
// calculate with it, so the producer formats it once.
class value {
 public:
  enum class kind { null, boolean, string, list, object };

  value() = default;
  value(const bool b) : kind_(kind::boolean), bool_(b) {}                                 // NOLINT(google-explicit-constructor)
  value(const char *s) : kind_(kind::string), string_(s) {}                               // NOLINT(google-explicit-constructor)
  value(std::string s) : kind_(kind::string), string_(std::move(s)) {}                    // NOLINT(google-explicit-constructor)
  value(const int n) : kind_(kind::string), string_(std::to_string(n)) {}                 // NOLINT(google-explicit-constructor)
  value(const long n) : kind_(kind::string), string_(std::to_string(n)) {}                // NOLINT(google-explicit-constructor)
  value(const long long n) : kind_(kind::string), string_(std::to_string(n)) {}           // NOLINT(google-explicit-constructor)
  value(const unsigned long long n) : kind_(kind::string), string_(std::to_string(n)) {}  // NOLINT(google-explicit-constructor)
  // Fifteen significant digits: what a double holds exactly, so 1.21 prints
  // as 1.21 and not as the nearest binary fraction.
  value(const double n) : kind_(kind::string) {  // NOLINT(google-explicit-constructor)
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.15g", n);
    string_ = buffer;
  }

  static value list() {
    value v;
    v.kind_ = kind::list;
    return v;
  }
  static value object() {
    value v;
    v.kind_ = kind::object;
    return v;
  }

  kind type() const { return kind_; }
  bool is_list() const { return kind_ == kind::list; }
  bool is_object() const { return kind_ == kind::object; }

  // Append to a list. A value that is not a list becomes one.
  value &push_back(value v) {
    if (kind_ != kind::list) *this = list();
    items_.push_back(std::move(v));
    return items_.back();
  }
  // Set a member of an object, replacing one of the same name. A value that
  // is not an object becomes one.
  value &set(const std::string &key, value v) {
    if (kind_ != kind::object) *this = object();
    for (std::size_t i = 0; i < keys_.size(); ++i) {
      if (keys_[i] == key) {
        items_[i] = std::move(v);
        return items_[i];
      }
    }
    keys_.push_back(key);
    items_.push_back(std::move(v));
    return items_.back();
  }
  // The member of that name, or null: for anything but an object, and for an
  // object without it.
  const value *find(const std::string &key) const {
    if (kind_ != kind::object) return nullptr;
    for (std::size_t i = 0; i < keys_.size(); ++i) {
      if (keys_[i] == key) return &items_[i];
    }
    return nullptr;
  }
  // The items of a list; empty for anything else.
  const std::vector<value> &items() const {
    static const std::vector<value> none;
    return kind_ == kind::list ? items_ : none;
  }

  // Whether a section over this value is rendered.
  bool truthy() const {
    switch (kind_) {
      case kind::null:
        return false;
      case kind::boolean:
        return bool_;
      case kind::string:
        return !string_.empty();
      case kind::list:
        return !items_.empty();
      case kind::object:
        return true;
    }
    return false;
  }
  // What {{name}} prints. A list or an object prints nothing: there is no
  // one right way to write either, and a template that wants their content
  // opens a section.
  std::string to_string() const {
    switch (kind_) {
      case kind::boolean:
        return bool_ ? "true" : "false";
      case kind::string:
        return string_;
      default:
        return "";
    }
  }

 private:
  kind kind_ = kind::null;
  bool bool_ = false;
  std::string string_;
  // An object's members are keys_[i] -> items_[i], in the order they were
  // set; a list uses items_ alone. Two vectors rather than a map of value,
  // which would need the type complete inside its own definition.
  std::vector<std::string> keys_;
  std::vector<value> items_;
};

// & < > " and ' as entities: enough for element content and for a quoted
// attribute value, which is where a template puts a value.
inline std::string html_escape(const std::string &in) {
  std::string out;
  out.reserve(in.size());
  for (const char c : in) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      case '\'':
        out += "&#39;";
        break;
      default:
        out += c;
    }
  }
  return out;
}

struct options {
  // Applied to what {{name}} prints, never to {{{name}}} / {{&name}}. HTML by
  // default, as the format defines it; a plain-text template sets it empty.
  std::function<std::string(const std::string &)> escape = html_escape;
  // Fills in the text of the partial of that name and returns true, or
  // returns false for one it does not have - which renders as nothing. Unset:
  // no partial resolves.
  std::function<bool(const std::string &name, std::string &text)> partial;
  // How deep partials may nest. A partial that includes itself is legitimate
  // (it walks a tree and ends when the data does); this stops one that never
  // ends from taking the process with it.
  unsigned max_partial_depth = 32;
};

namespace detail {

enum class node_type { text, variable, raw_variable, section, inverted, partial };

struct node {
  node_type type = node_type::text;
  std::string text;    // text: the literal; otherwise the name
  std::string indent;  // partial: what stood before a standalone tag
  std::vector<node> children;
};

// How deep sections may nest; far past anything a template is written with.
static const std::size_t max_section_depth = 100;

inline bool is_blank(const char c) { return c == ' ' || c == '\t'; }

inline std::string trim(const std::string &s) {
  std::size_t b = 0, e = s.size();
  while (b < e && (is_blank(s[b]) || s[b] == '\r' || s[b] == '\n')) ++b;
  while (e > b && (is_blank(s[e - 1]) || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
  return s.substr(b, e - b);
}

inline std::size_t line_of(const std::string &text, const std::size_t pos) {
  std::size_t line = 1;
  for (std::size_t i = 0; i < pos && i < text.size(); ++i) {
    if (text[i] == '\n') ++line;
  }
  return line;
}

[[noreturn]] inline void fail(const std::string &text, const std::size_t pos, const std::string &what) {
  throw error("line " + std::to_string(line_of(text, pos)) + ": " + what);
}

// The tree of a template. One pass over the text: literal runs become text
// nodes, a tag becomes a node or opens / closes a frame of the section stack.
inline std::vector<node> parse(const std::string &text) {
  struct frame {
    node_type type;
    std::string name;
    std::size_t opened_at;
    std::vector<node> nodes;
  };
  std::vector<frame> stack;
  stack.push_back({node_type::text, "", 0, {}});

  std::string open = "{{", close = "}}";
  std::string literal;
  const auto flush = [&]() {
    if (literal.empty()) return;
    node n;
    n.text = std::move(literal);
    literal.clear();
    stack.back().nodes.push_back(std::move(n));
  };

  std::size_t pos = 0;
  while (pos < text.size()) {
    const std::size_t tag_start = text.find(open, pos);
    if (tag_start == std::string::npos) {
      literal.append(text, pos, std::string::npos);
      break;
    }
    literal.append(text, pos, tag_start - pos);

    std::size_t content_start = tag_start + open.size();
    if (content_start >= text.size()) fail(text, tag_start, "unclosed tag");
    char sigil = text[content_start];
    std::string closer = close;
    if (sigil == '{') {
      closer = "}" + close;
    } else if (sigil == '=') {
      closer = "=" + close;
    }
    const bool has_sigil = sigil == '{' || sigil == '=' || sigil == '!' || sigil == '#' || sigil == '^' || sigil == '/' || sigil == '>' || sigil == '&';
    if (has_sigil) {
      ++content_start;
    } else {
      sigil = 0;
    }
    const std::size_t content_end = text.find(closer, content_start);
    if (content_end == std::string::npos) fail(text, tag_start, "unclosed tag");
    const std::size_t tag_end = content_end + closer.size();
    // A comment keeps its text as it is; anything else is a name.
    const std::string content = trim(text.substr(content_start, content_end - content_start));

    // A tag that prints nothing itself and stands alone on its line takes the
    // whole line with it, so a template can be laid out with one tag per line
    // without every one of them leaving a blank line behind.
    std::string indent;
    bool standalone = false;
    if (sigil != 0 && sigil != '{' && sigil != '&') {
      const std::size_t prev_newline = tag_start == 0 ? std::string::npos : text.rfind('\n', tag_start - 1);
      const std::size_t line_start = prev_newline == std::string::npos ? 0 : prev_newline + 1;
      bool blank_before = true;
      for (std::size_t i = line_start; i < tag_start; ++i) {
        if (!is_blank(text[i])) {
          blank_before = false;
          break;
        }
      }
      std::size_t after = tag_end;
      while (after < text.size() && is_blank(text[after])) ++after;
      std::size_t next_line = std::string::npos;
      if (after == text.size()) {
        next_line = after;
      } else if (text[after] == '\n') {
        next_line = after + 1;
      } else if (text[after] == '\r' && after + 1 < text.size() && text[after + 1] == '\n') {
        next_line = after + 2;
      }
      // line_start >= pos: were an earlier tag on this line, the text before
      // this one would not be blank. So the blanks are the tail of `literal`.
      if (blank_before && next_line != std::string::npos && line_start >= pos) {
        standalone = true;
        indent = text.substr(line_start, tag_start - line_start);
        literal.erase(literal.size() - indent.size());
        pos = next_line;
      }
    }
    if (!standalone) pos = tag_end;

    switch (sigil) {
      case '!':
        break;
      case '=': {
        std::size_t split = 0;
        while (split < content.size() && !is_blank(content[split])) ++split;
        const std::string new_open = content.substr(0, split);
        const std::string new_close = trim(content.substr(split));
        if (new_open.empty() || new_close.empty() || new_close.find_first_of(" \t") != std::string::npos || new_open.find('=') != std::string::npos ||
            new_close.find('=') != std::string::npos)
          fail(text, tag_start, "invalid delimiters: " + content);
        open = new_open;
        close = new_close;
        break;
      }
      case '#':
      case '^':
        if (content.empty()) fail(text, tag_start, "section without a name");
        // Rendering, and freeing the tree, recurse once per level: without a
        // limit a template of nothing but nested sections overflows the stack.
        if (stack.size() > max_section_depth) fail(text, tag_start, "sections nest deeper than " + std::to_string(max_section_depth) + " levels");
        flush();
        stack.push_back({sigil == '#' ? node_type::section : node_type::inverted, content, tag_start, {}});
        break;
      case '/': {
        if (stack.size() == 1) fail(text, tag_start, "closing '" + content + "', which is not open");
        if (stack.back().name != content)
          fail(text, tag_start,
               "closing '" + content + "' while '" + stack.back().name + "' (line " + std::to_string(line_of(text, stack.back().opened_at)) + ") is open");
        flush();
        node n;
        n.type = stack.back().type;
        n.text = std::move(stack.back().name);
        n.children = std::move(stack.back().nodes);
        stack.pop_back();
        stack.back().nodes.push_back(std::move(n));
        break;
      }
      case '>': {
        if (content.empty()) fail(text, tag_start, "partial without a name");
        flush();
        node n;
        n.type = node_type::partial;
        n.text = content;
        n.indent = indent;
        stack.back().nodes.push_back(std::move(n));
        break;
      }
      default: {
        if (content.empty()) fail(text, tag_start, "tag without a name");
        flush();
        node n;
        n.type = sigil == 0 ? node_type::variable : node_type::raw_variable;
        n.text = content;
        stack.back().nodes.push_back(std::move(n));
      }
    }
  }
  if (stack.size() > 1) fail(text, stack.back().opened_at, "section '" + stack.back().name + "' is never closed");
  flush();
  return std::move(stack.back().nodes);
}

typedef std::vector<const value *> context_stack;

// A name is looked up from the innermost section outwards; the parts after a
// dot only inside what the first part found, so `a.b` never falls back to an
// outer `b`.
inline const value *lookup(const context_stack &context, const std::string &name) {
  if (name == ".") return context.back();
  std::size_t dot = name.find('.');
  const std::string first = name.substr(0, dot);
  const value *found = nullptr;
  for (std::size_t i = context.size(); i-- > 0 && found == nullptr;) found = context[i]->find(first);
  while (found != nullptr && dot != std::string::npos) {
    const std::size_t next = name.find('.', dot + 1);
    found = found->find(name.substr(dot + 1, next == std::string::npos ? std::string::npos : next - dot - 1));
    dot = next;
  }
  return found;
}

inline std::string indent_lines(const std::string &text, const std::string &indent) {
  if (indent.empty()) return text;
  std::string out;
  bool at_line_start = true;
  for (const char c : text) {
    if (at_line_start) {
      out += indent;
      at_line_start = false;
    }
    out += c;
    if (c == '\n') at_line_start = true;
  }
  return out;
}

inline void render(const std::vector<node> &nodes, context_stack &context, const options &opts, const unsigned depth, std::string &out) {
  for (const node &n : nodes) {
    switch (n.type) {
      case node_type::text:
        out += n.text;
        break;
      case node_type::variable:
      case node_type::raw_variable: {
        const value *v = lookup(context, n.text);
        if (v == nullptr) break;
        const std::string s = v->to_string();
        out += n.type == node_type::variable && opts.escape ? opts.escape(s) : s;
        break;
      }
      case node_type::section: {
        const value *v = lookup(context, n.text);
        if (v == nullptr || !v->truthy()) break;
        if (v->is_list()) {
          for (const value &item : v->items()) {
            context.push_back(&item);
            render(n.children, context, opts, depth, out);
            context.pop_back();
          }
        } else {
          context.push_back(v);
          render(n.children, context, opts, depth, out);
          context.pop_back();
        }
        break;
      }
      case node_type::inverted: {
        const value *v = lookup(context, n.text);
        if (v == nullptr || !v->truthy()) render(n.children, context, opts, depth, out);
        break;
      }
      case node_type::partial: {
        std::string text;
        if (!opts.partial || !opts.partial(n.text, text)) break;
        if (depth >= opts.max_partial_depth) throw error("partial '" + n.text + "' nests deeper than " + std::to_string(opts.max_partial_depth) + " levels");
        // A partial starts from the default delimiters and keeps its own
        // changes to them, so it is parsed on its own.
        render(parse(indent_lines(text, n.indent)), context, opts, depth + 1, out);
        break;
      }
    }
  }
}
}  // namespace detail

// A parsed template. Parsing throws mustache::error, with the line, for a
// tag or a section that is never closed and for a close that matches nothing;
// rendering throws only for partials nested past the limit.
class template_text {
 public:
  explicit template_text(const std::string &text) : nodes_(detail::parse(text)) {}

  std::string render(const value &data, const options &opts = options()) const {
    std::string out;
    detail::context_stack context;
    context.push_back(&data);
    detail::render(nodes_, context, opts, 0, out);
    return out;
  }

 private:
  std::vector<detail::node> nodes_;
};

inline std::string render(const std::string &text, const value &data, const options &opts = options()) { return template_text(text).render(data, opts); }

}  // namespace mustache
