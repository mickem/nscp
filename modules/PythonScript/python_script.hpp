// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/filesystem/path.hpp>
#include <list>
#include <memory>
#include <string>

#include "boost_python_wrapper.hpp"

struct python_script : public boost::noncopyable {
  std::string base_path;
  unsigned int plugin_id;
  std::shared_ptr<boost::python::dict> localDict;
  // What the script's entries in the agent's store are kept under: its alias,
  // or its file name when it was loaded without one.
  std::string storage_name;
  python_script(unsigned int plugin_id, const std::string base_path, const std::string plugin_alias, const std::string script_alias, const std::string script);
  ~python_script();
  bool callFunction(const std::string &functionName);
  bool callFunction(const std::string &functionName, unsigned int i1, const std::string &s1, const std::string &s2);
  bool callFunction(const std::string &functionName, const std::list<std::string> &args);
  void _exec(const std::string &scriptfile);

  static void init(const std::string &python_cache_path, const std::string &lib_python_path);
  static void destroy();
};
