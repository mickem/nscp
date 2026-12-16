// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

namespace scripts {

// The context a script's entries are stored under: "<script>/<context>".
//
// The core keeps the store per module, and every script a script module loads
// runs in that one module - so without the script in the context, two scripts
// that both picked "state" would be reading and overwriting each other.
//
// The script part is escaped ("%" and "/"), so the first "/" always ends it
// and two different (script, context) pairs never compose to the same string:
// ("a/b", "c") is "a%2Fb/c", not the "a/b/c" that ("a", "b/c") is. The context
// is the script's own text and is kept as it is.
inline std::string storage_context(const std::string &script, const std::string &context) {
  std::string ret;
  ret.reserve(script.size() + context.size() + 1);
  for (const char c : script) {
    if (c == '%')
      ret += "%25";
    else if (c == '/')
      ret += "%2F";
    else
      ret += c;
  }
  ret += '/';
  ret += context;
  return ret;
}

}  // namespace scripts
