// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The text a mail client without HTML shows for an HTML body: what is left
// when the tags are taken away. It is the plain-text alternative of a mail
// whose target configures an HTML template and no text one.
//
// This is not an HTML parser and does not try to be. It reads the rendered
// output of a template the operator wrote, so it has to cope with ordinary
// markup, not with every document; what it must never do is turn the text
// into something else, which is why an unknown tag is dropped and an unknown
// entity is left as it stands.
//
//   - the end of a block (p, div, tr, li, h1-h6, pre, table) and <br> end
//     the line; a table cell ends in a gap, so a row reads across
//   - <head>, <style> and <script> go, with what they contain
//   - white space collapses as it does on screen, except inside <pre>
//   - &lt; &gt; &amp; &quot; &apos; &nbsp; and &#NN; / &#xNN; are decoded,
//     after the tags are gone, so text that was "&lt;b&gt;" stays text

#include <string>

namespace smtp_client {

namespace html_detail {
inline char lower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// The name of the tag starting at text[pos] == '<': lower case, without the
// slash of a closing tag, which is reported through `closing`.
inline std::string tag_name(const std::string &text, std::size_t pos, bool &closing) {
  ++pos;
  closing = pos < text.size() && text[pos] == '/';
  if (closing) ++pos;
  std::string name;
  while (pos < text.size()) {
    const char c = lower(text[pos]);
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) break;
    name.push_back(c);
    ++pos;
  }
  return name;
}

inline bool ends_line(const std::string &name) {
  static const char *const blocks[] = {"p", "div", "tr", "li", "h1", "h2", "h3", "h4", "h5", "h6", "pre", "table", "ul", "ol", "blockquote"};
  for (const char *b : blocks) {
    if (name == b) return true;
  }
  return false;
}

inline void append_utf8(std::string &out, const unsigned long cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

// Decodes the entity starting at text[pos] == '&' into `out` and returns how
// many characters it took, or 0 when it is not one this knows.
inline std::size_t decode_entity(const std::string &text, const std::size_t pos, std::string &out) {
  const std::size_t end = text.find(';', pos);
  if (end == std::string::npos || end - pos > 10) return 0;
  const std::string name = text.substr(pos + 1, end - pos - 1);
  static const struct {
    const char *name;
    const char *text;
  } named[] = {{"lt", "<"}, {"gt", ">"}, {"amp", "&"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}};
  for (const auto &n : named) {
    if (name == n.name) {
      out += n.text;
      return end - pos + 1;
    }
  }
  if (name.size() < 2 || name[0] != '#') return 0;
  const bool hex = name[1] == 'x' || name[1] == 'X';
  unsigned long cp = 0;
  for (std::size_t i = hex ? 2 : 1; i < name.size(); ++i) {
    const char c = lower(name[i]);
    unsigned digit;
    if (c >= '0' && c <= '9')
      digit = static_cast<unsigned>(c - '0');
    else if (hex && c >= 'a' && c <= 'f')
      digit = static_cast<unsigned>(c - 'a' + 10);
    else
      return 0;
    cp = cp * (hex ? 16 : 10) + digit;
    if (cp > 0x10FFFF) return 0;
  }
  if ((hex && name.size() == 2) || cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
  // A control character has no business in the text, whatever spelled it.
  if (cp < 0x20 && cp != '\n' && cp != '\t') cp = ' ';
  append_utf8(out, cp);
  return end - pos + 1;
}
}  // namespace html_detail

inline std::string html_to_text(const std::string &html) {
  std::string out;
  out.reserve(html.size() / 2);
  bool in_pre = false;
  bool pre_start = false;
  // White space seen and not yet written: it is written, as one space, only
  // once there is text to separate.
  bool pending_space = false;
  // Line breaks owed before the next text. Asked for by the end of a block,
  // and capped so that nested blocks closing together leave one blank line.
  int pending_breaks = 0;

  const auto put = [&](const std::string &text) {
    if (!out.empty()) {
      for (int i = 0; i < pending_breaks; ++i) out.push_back('\n');
      if (pending_breaks == 0 && pending_space) out.push_back(' ');
    }
    pending_breaks = 0;
    pending_space = false;
    out += text;
  };
  const auto line_break = [&](const int at_least) {
    if (pending_breaks < at_least) pending_breaks = at_least;
    pending_space = false;
  };

  std::size_t pos = 0;
  while (pos < html.size()) {
    const char c = html[pos];
    if (c == '<') {
      if (html.compare(pos, 4, "<!--") == 0) {
        const std::size_t end = html.find("-->", pos + 4);
        pos = end == std::string::npos ? html.size() : end + 3;
        continue;
      }
      const std::size_t close = html.find('>', pos);
      bool closing = false;
      const std::string name = html_detail::tag_name(html, pos, closing);
      if (close == std::string::npos || name.empty()) {
        // Not a tag: a "<" that is just a character.
        put("<");
        ++pos;
        continue;
      }
      pos = close + 1;
      if (!closing && (name == "head" || name == "style" || name == "script")) {
        // Skip to the matching close tag; without one, the rest is not text.
        std::size_t end = pos;
        for (;;) {
          end = html.find("</", end);
          if (end == std::string::npos) break;
          bool c2 = false;
          if (html_detail::tag_name(html, end, c2) == name) break;
          end += 2;
        }
        if (end == std::string::npos) {
          pos = html.size();
        } else {
          const std::size_t after = html.find('>', end);
          pos = after == std::string::npos ? html.size() : after + 1;
        }
        continue;
      }
      if (name == "pre") {
        in_pre = !closing;
        pre_start = !closing;
      }
      if (name == "br") {
        // Each <br> is a line of its own, where the ends of nested blocks
        // closing together are one.
        ++pending_breaks;
        pending_space = false;
      } else if (name == "td" || name == "th") {
        if (closing) put("  ");
      } else if (html_detail::ends_line(name)) {
        line_break(name == "p" || name[0] == 'h' ? 2 : 1);
      }
      continue;
    }
    if (c == '&') {
      std::string decoded;
      const std::size_t used = html_detail::decode_entity(html, pos, decoded);
      if (used > 0) {
        put(decoded);
        pos += used;
        continue;
      }
      put("&");
      ++pos;
      continue;
    }
    if (c == '\r') {
      ++pos;
      continue;
    }
    if (in_pre) {
      if (c != '\n') {
        put(std::string(1, c));
      } else if (!pre_start) {
        // The line break straight after <pre> is markup; every other one is
        // content, blank lines included.
        ++pending_breaks;
      }
      pre_start = false;
      ++pos;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\n') {
      if (pending_breaks == 0) pending_space = true;
      ++pos;
      continue;
    }
    put(std::string(1, c));
    ++pos;
  }

  // Trailing gaps of table rows, and a final line break.
  std::string trimmed;
  trimmed.reserve(out.size());
  std::size_t line_start = 0;
  while (line_start <= out.size()) {
    std::size_t line_end = out.find('\n', line_start);
    if (line_end == std::string::npos) line_end = out.size();
    std::size_t last = line_end;
    while (last > line_start && (out[last - 1] == ' ' || out[last - 1] == '\t')) --last;
    trimmed.append(out, line_start, last - line_start);
    if (line_end == out.size()) break;
    trimmed.push_back('\n');
    line_start = line_end + 1;
  }
  if (!trimmed.empty() && trimmed.back() != '\n') trimmed.push_back('\n');
  return trimmed;
}

}  // namespace smtp_client
