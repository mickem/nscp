// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// One-line templates - a mail subject, a syslog tag, a template typed
// straight into an ini value - over the same document a Mustache template is
// rendered against (notification/document.hpp).
//
//   ${name}  %(name)   the spellings the checks' top-syntax / detail-syntax
//                      already use
//   %name%             what SMTPClient and SyslogClient took before there was
//                      a document: %source% and %message% keep working, and
//                      every other field is reachable the same way
//
// A placeholder that names nothing in the document, or names a
// list or an object, is left exactly as written: "100% of %quota%" in a
// template that predates this must come out the way it always did, and a
// typo is easier to spot as `${stauts}` in the mail than as a hole.
//
// One pass over the template: what a placeholder expands to is never scanned
// again, so check output that happens to contain `%source%` is printed, not
// expanded. (Two chained replace() calls, which this replaces, expanded it.)

#include <mustache/mustache.hpp>
#include <string>

namespace notification {

namespace detail {
inline bool is_name_char(const char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}
inline bool is_name(const std::string &s) {
  if (s.empty()) return false;
  for (const char c : s) {
    if (!is_name_char(c)) return false;
  }
  return true;
}
// The text a name stands for, when it stands for text.
inline bool resolve(const mustache::value &document, const std::string &name, std::string &out) {
  if (!is_name(name)) return false;
  mustache::detail::context_stack context;
  context.push_back(&document);
  const mustache::value *v = mustache::detail::lookup(context, name);
  if (v == nullptr || v->is_list() || v->is_object() || v->type() == mustache::value::kind::null) return false;
  out = v->to_string();
  return true;
}
}  // namespace detail

inline std::string render_line(const std::string &tpl, const mustache::value &document) {
  std::string out;
  out.reserve(tpl.size());
  std::size_t pos = 0;
  while (pos < tpl.size()) {
    const char c = tpl[pos];
    std::size_t name_start = std::string::npos;
    char closer = 0;
    if (c == '$' && pos + 1 < tpl.size() && tpl[pos + 1] == '{') {
      name_start = pos + 2;
      closer = '}';
    } else if (c == '%' && pos + 1 < tpl.size() && tpl[pos + 1] == '(') {
      name_start = pos + 2;
      closer = ')';
    } else if (c == '%') {
      name_start = pos + 1;
      closer = '%';
    }
    if (name_start != std::string::npos) {
      const std::size_t name_end = tpl.find(closer, name_start);
      std::string text;
      if (name_end != std::string::npos && detail::resolve(document, tpl.substr(name_start, name_end - name_start), text)) {
        out += text;
        pos = name_end + 1;
        continue;
      }
    }
    out += c;
    ++pos;
  }
  return out;
}

// `\n` typed into an ini value - which cannot hold a line break - as the line
// break it asks for. Applied to a template, never to what is rendered into it.
inline std::string expand_newlines(const std::string &tpl) {
  std::string out;
  out.reserve(tpl.size());
  for (std::size_t i = 0; i < tpl.size(); ++i) {
    if (tpl[i] == '\\' && i + 1 < tpl.size() && tpl[i + 1] == 'n') {
      out += '\n';
      ++i;
    } else {
      out += tpl[i];
    }
  }
  return out;
}

// For a value headed into a single-line context - a header, a log record:
// CR, LF and the other control bytes become spaces, so what a check printed
// cannot start a header or a record of its own.
inline std::string single_line(std::string text) {
  for (char &c : text) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
  }
  return text;
}

}  // namespace notification
