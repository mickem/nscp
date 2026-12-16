// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// What the specification's cases (mustache_spec_test.cpp) do not cover: the
// errors, the options, and the places this engine decides for itself.

#include <gtest/gtest.h>

#include <mustache/mustache.hpp>
#include <string>

namespace {

using mustache::value;

std::string parse_error(const std::string &text) {
  try {
    mustache::template_text parsed(text);
  } catch (const mustache::error &e) {
    return e.what();
  }
  return "";
}

value process_table() {
  value rows = value::list();
  for (const auto &row : {std::make_pair("chrome.exe", "41%"), std::make_pair("sqlservr.exe", "22%")}) {
    value cells = value::list();
    cells.push_back(row.first);
    cells.push_back(row.second);
    rows.push_back(std::move(cells));
  }
  value doc = value::object();
  doc.set("rows", std::move(rows));
  return doc;
}

}  // namespace

TEST(MustacheValue, NumbersPrintAsWritten) {
  EXPECT_EQ(value(85).to_string(), "85");
  EXPECT_EQ(value(-3LL).to_string(), "-3");
  EXPECT_EQ(value(1.21).to_string(), "1.21");
  EXPECT_EQ(value(0.1 + 0.2).to_string(), "0.3");
}

TEST(MustacheValue, SettingAMemberTwiceReplacesIt) {
  value doc = value::object();
  doc.set("status", "OK");
  doc.set("status", "CRITICAL");
  EXPECT_EQ(mustache::render("{{status}}", doc), "CRITICAL");
}

TEST(MustacheValue, AListAndAnObjectPrintNothing) {
  value doc = value::object();
  doc.set("list", value::list()).push_back("x");
  doc.set("object", value::object()).set("k", "v");
  EXPECT_EQ(mustache::render("[{{list}}{{object}}]", doc), "[]");
}

TEST(MustacheSections, AnEmptyStringIsNotSet) {
  // The document says "" for "nothing to say", and a template has to be able
  // to leave the sentence out.
  value doc = value::object();
  doc.set("previous", "");
  EXPECT_EQ(mustache::render("{{#previous}}Was {{previous}}. {{/previous}}Now.", doc), "Now.");
  EXPECT_EQ(mustache::render("{{^previous}}First result. {{/previous}}Now.", doc), "First result. Now.");
  doc.set("previous", "OK");
  EXPECT_EQ(mustache::render("{{#previous}}Was {{previous}}. {{/previous}}Now.", doc), "Was OK. Now.");
}

TEST(MustacheSections, ZeroIsSet) {
  // A number is the text it prints as, and "0" is something to say: a
  // threshold of 0 must not make its row disappear.
  value doc = value::object();
  doc.set("warn", 0);
  EXPECT_EQ(mustache::render("{{#warn}}warn {{warn}}{{/warn}}", doc), "warn 0");
}

TEST(MustacheSections, ARowOfCellsIsAListOfLists) {
  // The shape a context table has: rows, each a list of cells, with no names
  // to ask for - so the row and the cell are both the implicit item.
  EXPECT_EQ(mustache::render("{{#rows}}{{#.}}{{.}}  {{/.}}\n{{/rows}}", process_table()), "chrome.exe  41%  \nsqlservr.exe  22%  \n");
}

TEST(MustacheSections, StandaloneTagsLeaveNoBlankLines) {
  const std::string text =
      "<table>\n"
      "  {{#rows}}\n"
      "  <tr>{{#.}}<td>{{.}}</td>{{/.}}</tr>\n"
      "  {{/rows}}\n"
      "</table>\n";
  EXPECT_EQ(mustache::render(text, process_table()),
            "<table>\n"
            "  <tr><td>chrome.exe</td><td>41%</td></tr>\n"
            "  <tr><td>sqlservr.exe</td><td>22%</td></tr>\n"
            "</table>\n");
}

TEST(MustacheEscaping, CheckOutputCannotBecomeMarkup) {
  value doc = value::object();
  doc.set("output", "<script>alert('x')</script> & \"more\"");
  EXPECT_EQ(mustache::render("<pre>{{output}}</pre>", doc), "<pre>&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt; &amp; &quot;more&quot;</pre>");
  // The same value inside an attribute cannot close it.
  doc.set("title", "\" onmouseover=\"x");
  EXPECT_EQ(mustache::render("<a title=\"{{title}}\">", doc), "<a title=\"&quot; onmouseover=&quot;x\">");
}

TEST(MustacheEscaping, RawTagsAreNotEscaped) {
  value doc = value::object();
  doc.set("html", "<b>bold</b>");
  EXPECT_EQ(mustache::render("{{{html}}} {{&html}}", doc), "<b>bold</b> <b>bold</b>");
}

TEST(MustacheEscaping, APlainTextTemplateTurnsEscapingOff) {
  value doc = value::object();
  doc.set("output", "used > 85% & rising");
  mustache::options plain;
  plain.escape = nullptr;
  EXPECT_EQ(mustache::render("{{output}}", doc, plain), "used > 85% & rising");
}

TEST(MustacheEscaping, WhatAValueExpandsToIsNotParsedAgain) {
  value doc = value::object();
  doc.set("output", "{{secret}} {{#rows}}x{{/rows}}");
  doc.set("secret", "hunter2");
  mustache::options plain;
  plain.escape = nullptr;
  EXPECT_EQ(mustache::render("{{output}}", doc, plain), "{{secret}} {{#rows}}x{{/rows}}");
}

TEST(MustacheErrors, AnUnclosedSectionNamesItsLine) { EXPECT_EQ(parse_error("line one\n{{#rows}}\nnever closed\n"), "line 2: section 'rows' is never closed"); }

TEST(MustacheErrors, AMismatchedCloseNamesBoth) {
  EXPECT_EQ(parse_error("{{#rows}}\n{{#perf}}\n{{/rows}}\n"), "line 3: closing 'rows' while 'perf' (line 2) is open");
}

TEST(MustacheErrors, ACloseWithNothingOpen) { EXPECT_EQ(parse_error("text {{/rows}}"), "line 1: closing 'rows', which is not open"); }

TEST(MustacheErrors, AnUnclosedTag) {
  EXPECT_EQ(parse_error("a\nb {{name"), "line 2: unclosed tag");
  EXPECT_EQ(parse_error("{{{name}}"), "line 1: unclosed tag");
  EXPECT_EQ(parse_error("text {{"), "line 1: unclosed tag");
}

TEST(MustacheErrors, ATagWithoutAName) {
  EXPECT_EQ(parse_error("{{}}"), "line 1: tag without a name");
  EXPECT_EQ(parse_error("{{# }}x{{/ }}"), "line 1: section without a name");
}

TEST(MustacheErrors, InvalidDelimiters) {
  EXPECT_NE(parse_error("{{=<%=}}"), "");
  EXPECT_NE(parse_error("{{== ==}}"), "");
}

TEST(MustacheErrors, SectionsNestedTooDeepAreRefused) {
  // Rendering recurses once per level, so nesting without a limit is a stack
  // overflow rather than an error.
  const auto nested = [](const std::size_t depth) {
    std::string text;
    for (std::size_t i = 0; i < depth; ++i) text += i % 2 == 0 ? "{{#a}}" : "{{^b}}";
    text += "x";
    for (std::size_t i = depth; i-- > 0;) text += i % 2 == 0 ? "{{/a}}" : "{{/b}}";
    return text;
  };
  value doc = value::object();
  doc.set("a", true);
  EXPECT_EQ(mustache::render(nested(100), doc), "x");
  EXPECT_EQ(parse_error(nested(101)), "line 1: sections nest deeper than 100 levels");
  EXPECT_EQ(parse_error(nested(40000)), "line 1: sections nest deeper than 100 levels");
  // Sections side by side are not nesting.
  std::string siblings;
  for (int i = 0; i < 500; ++i) siblings += "{{#a}}x{{/a}}";
  EXPECT_EQ(mustache::render(siblings, doc), std::string(500, 'x'));
}

TEST(MustacheErrors, AValidTemplateDoesNotThrow) { EXPECT_EQ(parse_error("{{#a}}{{b}}{{/a}}{{! note }}{{^c}}d{{/c}}"), ""); }

TEST(MustachePartials, AMissingPartialRendersAsNothing) {
  mustache::options opts;
  opts.partial = [](const std::string &, std::string &) { return false; };
  EXPECT_EQ(mustache::render("[{{> footer}}]", value::object(), opts), "[]");
  // And with no resolver at all.
  EXPECT_EQ(mustache::render("[{{> footer}}]", value::object()), "[]");
}

TEST(MustachePartials, APartialThatNeverEndsIsStopped) {
  mustache::options opts;
  opts.partial = [](const std::string &, std::string &text) {
    text = "x{{> again}}";
    return true;
  };
  EXPECT_THROW(mustache::render("{{> again}}", value::object(), opts), mustache::error);
}

TEST(MustacheTemplate, AParsedTemplateRendersMoreThanOnce) {
  const mustache::template_text parsed("{{status}}");
  value doc = value::object();
  doc.set("status", "OK");
  EXPECT_EQ(parsed.render(doc), "OK");
  doc.set("status", "WARNING");
  EXPECT_EQ(parsed.render(doc), "WARNING");
}

TEST(MustacheTemplate, WindowsLineEndingsSurvive) {
  value doc = value::object();
  doc.set("on", true);
  EXPECT_EQ(mustache::render("a\r\n{{#on}}\r\nb\r\n{{/on}}\r\nc\r\n", doc), "a\r\nb\r\nc\r\n");
}
