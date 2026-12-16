// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Runs the Mustache specification's own cases (https://github.com/mustache/spec,
// vendored under include/mustache/spec/) against the engine: each case is a
// template, the data to render it against, the partials it may include, and
// the exact text that must come out.

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <fstream>
#include <mustache/mustache.hpp>
#include <sstream>
#include <string>

#ifndef MUSTACHE_SPEC_DIR
#error "MUSTACHE_SPEC_DIR must name the directory holding the specification's json files"
#endif

namespace {

mustache::value to_value(const boost::json::value &j) {
  switch (j.kind()) {
    case boost::json::kind::bool_:
      return mustache::value(j.as_bool());
    case boost::json::kind::int64:
      return mustache::value(static_cast<long long>(j.as_int64()));
    case boost::json::kind::uint64:
      return mustache::value(static_cast<unsigned long long>(j.as_uint64()));
    case boost::json::kind::double_:
      return mustache::value(j.as_double());
    case boost::json::kind::string:
      return mustache::value(std::string(j.as_string().c_str()));
    case boost::json::kind::array: {
      mustache::value list = mustache::value::list();
      for (const boost::json::value &item : j.as_array()) list.push_back(to_value(item));
      return list;
    }
    case boost::json::kind::object: {
      mustache::value object = mustache::value::object();
      for (const auto &member : j.as_object()) object.set(std::string(member.key()), to_value(member.value()));
      return object;
    }
    default:
      return mustache::value();
  }
}

boost::json::value load(const std::string &name) {
  const std::string path = std::string(MUSTACHE_SPEC_DIR) + "/" + name + ".json";
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error("cannot open " + path);
  std::stringstream text;
  text << file.rdbuf();
  return boost::json::parse(text.str());
}

// How many cases each file is expected to hold, so a file that failed to
// load - or an update of the vendored copy that dropped cases - is a failure
// and not a quieter run.
void run_spec(const std::string &name, const std::size_t expected_cases) {
  const boost::json::value spec = load(name);
  const boost::json::array &tests = spec.at("tests").as_array();
  EXPECT_EQ(tests.size(), expected_cases);
  for (const boost::json::value &test : tests) {
    const boost::json::object &t = test.as_object();
    const std::string title = std::string(t.at("name").as_string().c_str());
    SCOPED_TRACE(name + ": " + title + " - " + std::string(t.at("desc").as_string().c_str()));

    mustache::options opts;
    if (const boost::json::value *partials = t.if_contains("partials")) {
      const boost::json::object map = partials->as_object();
      opts.partial = [map](const std::string &partial, std::string &text) {
        const boost::json::value *found = map.if_contains(partial);
        if (found == nullptr) return false;
        text = std::string(found->as_string().c_str());
        return true;
      };
    }
    std::string rendered;
    try {
      rendered = mustache::render(std::string(t.at("template").as_string().c_str()), to_value(t.at("data")), opts);
    } catch (const std::exception &e) {
      ADD_FAILURE() << "threw: " << e.what();
      continue;
    }
    EXPECT_EQ(rendered, std::string(t.at("expected").as_string().c_str()));
  }
}

}  // namespace

TEST(MustacheSpec, Comments) { run_spec("comments", 12); }
TEST(MustacheSpec, Delimiters) { run_spec("delimiters", 14); }
TEST(MustacheSpec, Interpolation) { run_spec("interpolation", 42); }
TEST(MustacheSpec, Inverted) { run_spec("inverted", 22); }
TEST(MustacheSpec, Partials) { run_spec("partials", 12); }
TEST(MustacheSpec, Sections) { run_spec("sections", 34); }
