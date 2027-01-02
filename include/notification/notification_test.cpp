// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <notification/document.hpp>
#include <notification/line_template.hpp>
#include <string>
#include <utility>
#include <vector>

namespace {

PB::Commands::QueryResponseMessage::Response drive_result() {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("check_drivesize");
  r.set_alias("disk_c");
  r.set_result(PB::Common::ResultCode::CRITICAL);
  auto *line = r.add_lines();
  line->set_message("C: 37.4GB/39.3GB used");
  auto *perf = line->add_perf();
  perf->set_alias("C: used");
  auto *value = perf->mutable_float_value();
  value->set_value(37.4);
  value->set_unit("GB");
  value->mutable_warning()->set_value(33.4);
  value->mutable_critical()->set_value(37.3);
  value->mutable_minimum()->set_value(0);
  value->mutable_maximum()->set_value(39.3);
  return r;
}

mustache::value drive_document() { return notification::build_document(drive_result(), "web01", "2026-12-15 10:00:00"); }

std::string line(const std::string &tpl) { return notification::render_line(tpl, drive_document()); }

}  // namespace

// --- render_line -------------------------------------------------------------

TEST(LineTemplate, AllThreeSpellingsReachTheSameField) {
  EXPECT_EQ(line("${status}"), "CRITICAL");
  EXPECT_EQ(line("%(status)"), "CRITICAL");
  EXPECT_EQ(line("%status%"), "CRITICAL");
}

TEST(LineTemplate, TheOlderPlaceholdersKeepTheirMeaning) {
  // What SMTPClient substituted before there was a document: %source% the
  // name the result was submitted under, %message% the Nagios plugin string.
  EXPECT_EQ(line("Hello, this is %source% reporting %message%!"), "Hello, this is disk_c reporting C: 37.4GB/39.3GB used|'C: used'=37.4GB;33.4;37.3;0;39.3!");
}

TEST(LineTemplate, ASubjectFromSeveralFields) { EXPECT_EQ(line("${alias} on ${host} is ${status}"), "disk_c on web01 is CRITICAL"); }

TEST(LineTemplate, AnUnknownNameIsLeftAsWritten) {
  EXPECT_EQ(line("${stauts} %(nope) %nope%"), "${stauts} %(nope) %nope%");
  // Text that only looks like a placeholder.
  EXPECT_EQ(line("100% of quota, 5% free"), "100% of quota, 5% free");
  EXPECT_EQ(line("costs $5 ${"), "costs $5 ${");
  EXPECT_EQ(line("50%"), "50%");
}

TEST(LineTemplate, AListOrAnObjectIsLeftAsWritten) { EXPECT_EQ(line("${lines}"), "${lines}"); }

TEST(LineTemplate, ABooleanPrintsAsAWord) { EXPECT_EQ(line("${is_problem}/${is_ok}"), "true/false"); }

TEST(LineTemplate, WhatAPlaceholderExpandsToIsNotScannedAgain) {
  // Check output is not the operator's template: a process named after a
  // placeholder must be printed, not expanded.
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("check_process");
  r.set_result(PB::Common::ResultCode::WARNING);
  r.add_lines()->set_message("%source% ${host} is running");
  const mustache::value doc = notification::build_document(r, "web01", "now");
  EXPECT_EQ(notification::render_line("%message% [%source%]", doc), "%source% ${host} is running [check_process]");
}

TEST(LineTemplate, NewlinesAreExpandedInTheTemplateOnly) {
  EXPECT_EQ(notification::expand_newlines("a\\nb"), "a\nb");
  EXPECT_EQ(notification::expand_newlines("no breaks \\t here\\"), "no breaks \\t here\\");
}

TEST(LineTemplate, SingleLineNeutralisesControlBytes) {
  EXPECT_EQ(notification::single_line("disk full\r\nBcc: attacker@example.com"), "disk full  Bcc: attacker@example.com");
  EXPECT_EQ(notification::single_line(std::string("a\0b\tc\x7f", 6)), "a b c ");
  EXPECT_EQ(notification::single_line("r\xc3\xa4ksm\xc3\xb6rg\xc3\xa5s"), "r\xc3\xa4ksm\xc3\xb6rg\xc3\xa5s") << "UTF-8 is not control bytes";
}

// --- build_document ----------------------------------------------------------

TEST(NotificationDocument, DescribesTheResult) {
  EXPECT_EQ(line("${host}|${time}|${alias}|${source}|${command}|${status}"), "web01|2026-12-15 10:00:00|disk_c|disk_c|check_drivesize|CRITICAL");
  EXPECT_EQ(line("${output}"), "C: 37.4GB/39.3GB used");
  EXPECT_EQ(line("${perfdata}"), "'C: used'=37.4GB;33.4;37.3;0;39.3");
}

TEST(NotificationDocument, TheAliasFallsBackToTheCommand) {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("check_cpu");
  r.set_result(PB::Common::ResultCode::OK);
  const mustache::value doc = notification::build_document(r, "h", "t");
  EXPECT_EQ(notification::render_line("${alias}/${source}", doc), "check_cpu/check_cpu");
}

TEST(NotificationDocument, ExactlyOneStatusFlagIsSet) {
  const struct {
    PB::Common::ResultCode code;
    const char *expected;
  } cases[] = {{PB::Common::ResultCode::OK, "OK ok"},
               {PB::Common::ResultCode::WARNING, "WARNING warning problem"},
               {PB::Common::ResultCode::CRITICAL, "CRITICAL critical problem"},
               {PB::Common::ResultCode::UNKNOWN, "UNKNOWN unknown problem"}};
  for (const auto &c : cases) {
    PB::Commands::QueryResponseMessage::Response r;
    r.set_command("c");
    r.set_result(c.code);
    const mustache::value doc = notification::build_document(r, "h", "t");
    mustache::options plain;
    plain.escape = nullptr;
    EXPECT_EQ(mustache::render("{{status}}{{#is_ok}} ok{{/is_ok}}{{#is_warning}} warning{{/is_warning}}{{#is_critical}} critical{{/is_critical}}"
                               "{{#is_unknown}} unknown{{/is_unknown}}{{#is_problem}} problem{{/is_problem}}",
                               doc, plain),
              c.expected);
  }
}

TEST(NotificationDocument, PerformanceDataIsATableATemplateCanWalk) {
  mustache::options plain;
  plain.escape = nullptr;
  EXPECT_EQ(mustache::render("{{#has_perf}}{{#lines}}{{#perf}}{{alias}}={{value}}{{unit}}{{#warn}} warn {{warn}}{{/warn}} crit {{crit}} [{{min}}..{{max}}]\n"
                             "{{/perf}}{{/lines}}{{/has_perf}}",
                             drive_document(), plain),
            "C: used=37.4GB warn 33.4 crit 37.3 [0..39.3]\n");
}

TEST(NotificationDocument, AThresholdWrittenAsARangeIsKeptAsWritten) {
  PB::Commands::QueryResponseMessage::Response r = drive_result();
  auto *value = r.mutable_lines(0)->mutable_perf(0)->mutable_float_value();
  value->set_warning_range("10:20");
  value->set_critical_range("@0:90");
  const mustache::value doc = notification::build_document(r, "h", "t");
  mustache::options plain;
  plain.escape = nullptr;
  EXPECT_EQ(mustache::render("{{#lines}}{{#perf}}{{warn}} {{crit}}{{/perf}}{{/lines}}", doc, plain), "10:20 @0:90");
}

TEST(NotificationDocument, TheThresholdUnitIsSetOnlyForAPlainNumber) {
  mustache::options plain;
  plain.escape = nullptr;
  const std::string tpl = "{{#lines}}{{#perf}}[{{warn}}{{warn_unit}}] [{{crit}}{{crit_unit}}]{{/perf}}{{/lines}}";

  // A number: the unit of the value.
  EXPECT_EQ(mustache::render(tpl, drive_document(), plain), "[33.4GB] [37.3GB]");

  // A range: as written, no unit.
  PB::Commands::QueryResponseMessage::Response ranged = drive_result();
  auto *value = ranged.mutable_lines(0)->mutable_perf(0)->mutable_float_value();
  value->set_warning_range("10:20");
  value->set_critical_range("@0:90");
  EXPECT_EQ(mustache::render(tpl, notification::build_document(ranged, "h", "t"), plain), "[10:20] [@0:90]");

  // No threshold: nothing, not the unit on its own.
  PB::Commands::QueryResponseMessage::Response bare = drive_result();
  value = bare.mutable_lines(0)->mutable_perf(0)->mutable_float_value();
  value->clear_warning();
  value->clear_critical();
  EXPECT_EQ(mustache::render(tpl, notification::build_document(bare, "h", "t"), plain), "[] []");

  // A string value has no unit for either.
  PB::Commands::QueryResponseMessage::Response text;
  text.set_command("c");
  text.add_lines()->add_perf()->mutable_string_value()->set_value("0.29.0");
  EXPECT_EQ(mustache::render(tpl, notification::build_document(text, "h", "t"), plain), "[] []");
}

TEST(NotificationDocument, AResultWithoutPerformanceDataSaysSo) {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("check_service");
  r.set_result(PB::Common::ResultCode::OK);
  r.add_lines()->set_message("all services are ok");
  const mustache::value doc = notification::build_document(r, "h", "t");
  EXPECT_EQ(mustache::render("{{#has_perf}}perf{{/has_perf}}{{^has_perf}}none{{/has_perf}}", doc), "none");
  EXPECT_EQ(notification::render_line("[${perfdata}]", doc), "[]");
}

TEST(NotificationDocument, SeveralLinesAreKeptApartAndJoinedInOutput) {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("c");
  r.set_result(PB::Common::ResultCode::WARNING);
  r.add_lines()->set_message("first");
  r.add_lines()->set_message("second");
  const mustache::value doc = notification::build_document(r, "h", "t");
  EXPECT_EQ(notification::render_line("${output}", doc), "first\nsecond");
  EXPECT_EQ(mustache::render("{{#lines}}<{{message}}>{{/lines}}", doc), "<first><second>");
}

TEST(NotificationDocument, AStringValuedMetricHasNoThresholds) {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("c");
  r.set_result(PB::Common::ResultCode::OK);
  auto *perf = r.add_lines()->add_perf();
  perf->set_alias("version");
  perf->mutable_string_value()->set_value("0.29.0");
  const mustache::value doc = notification::build_document(r, "h", "t");
  EXPECT_EQ(mustache::render("{{#lines}}{{#perf}}{{alias}}={{value}}{{#warn}}!{{/warn}}{{/perf}}{{/lines}}", doc), "version=0.29.0");
}

// --- what a mail is about -----------------------------------------------------

TEST(NotificationDocument, AResultIsAResultAndCarriesNoStateFields) {
  const mustache::value doc = drive_document();
  EXPECT_EQ(notification::render_line("${kind} ${kind_title}", doc), "result NSClient++");
  EXPECT_EQ(notification::render_line("${previous} ${since} ${duration} ${count} ${incident}", doc), "${previous} ${since} ${duration} ${count} ${incident}");
  EXPECT_EQ(mustache::render("{{#is_result}}r{{/is_result}}{{#is_new_problem}}p{{/is_new_problem}}{{#since}}s{{/since}}", doc), "r");
}

TEST(NotificationDocument, AChangeCarriesWhatItWasAndSinceWhen) {
  notification::state st;
  st.kind = "change";
  st.previous = "WARNING";
  st.since = "2026-12-15 09:00:00";
  st.duration = "1h";
  st.count = 3;
  st.incident = "0f3a";
  const mustache::value doc = notification::build_document(drive_result(), "web01", "2026-12-15 10:00:00", st);
  EXPECT_EQ(notification::render_line("[${kind_title}] ${kind}: ${previous} -> ${status} since ${since} (${duration}), ${count} runs, ${incident}", doc),
            "[CHANGE] change: WARNING -> CRITICAL since 2026-12-15 09:00:00 (1h), 3 runs, 0f3a");
  EXPECT_EQ(mustache::render("{{#is_change}}c{{/is_change}}{{#is_result}}r{{/is_result}}{{#is_problem}}P{{/is_problem}}", doc), "cP")
      << "is_problem is still about the status";
}

TEST(NotificationDocument, EachKindHasATitleAndAFlag) {
  for (const auto &k : std::vector<std::pair<std::string, std::string> >{{"problem", "PROBLEM"},
                                                                         {"reminder", "REMINDER"},
                                                                         {"recovery", "RECOVERY"},
                                                                         {"change", "CHANGE"},
                                                                         {"removed", "REMOVED"},
                                                                         {"result", "NSClient++"}}) {
    notification::state st;
    st.kind = k.first;
    const mustache::value doc = notification::build_document(drive_result(), "web01", "now", st);
    EXPECT_EQ(notification::render_line("${kind_title}", doc), k.second);
    const std::string flags = mustache::render(
        "{{#is_new_problem}}problem{{/is_new_problem}}{{#is_reminder}}reminder{{/is_reminder}}{{#is_recovery}}recovery{{/is_recovery}}"
        "{{#is_change}}change{{/is_change}}{{#is_removed}}removed{{/is_removed}}{{#is_result}}result{{/is_result}}",
        doc);
    EXPECT_EQ(flags, k.first);
  }
}

TEST(NotificationDocument, ADurationReadsLikeOne) {
  EXPECT_EQ(notification::format_duration(0), "0s");
  EXPECT_EQ(notification::format_duration(45), "45s");
  EXPECT_EQ(notification::format_duration(60), "1m");
  EXPECT_EQ(notification::format_duration(12 * 60 + 5), "12m 5s");
  EXPECT_EQ(notification::format_duration(2 * 3600 + 5 * 60 + 9), "2h 5m");
  EXPECT_EQ(notification::format_duration(3 * 86400 + 4 * 3600 + 59), "3d 4h");
  EXPECT_EQ(notification::format_duration(-5), "0s");
}

// --- The context: cut to what a mail carries ---------------------------------

namespace {

notification::context_table table_of(const std::string &name, const std::size_t columns, const std::size_t rows, const std::string &cell = "x") {
  notification::context_table t;
  t.name = name;
  t.title = "Title of " + name;
  for (std::size_t c = 0; c < columns; ++c) t.columns.push_back("c" + std::to_string(c));
  for (std::size_t r = 0; r < rows; ++r) t.rows.push_back(std::vector<std::string>(columns, cell));
  return t;
}

notification::context context_of(std::vector<notification::context_table> tables) {
  notification::context c;
  c.tables = std::move(tables);
  return c;
}

}  // namespace

TEST(ContextCaps, WhatFitsIsLeftAsItIs) {
  const notification::context in = context_of({table_of("processes.top_cpu", 3, 5, "acme")});
  const notification::context out = notification::cap_context(in);
  ASSERT_EQ(out.tables.size(), 1u);
  EXPECT_EQ(out.tables[0].name, "processes.top_cpu");
  EXPECT_EQ(out.tables[0].title, "Title of processes.top_cpu");
  EXPECT_EQ(out.tables[0].columns, in.tables[0].columns);
  EXPECT_EQ(out.tables[0].rows, in.tables[0].rows);
  EXPECT_EQ(out.tables[0].more, 0u);
  EXPECT_FALSE(out.truncated);
}

TEST(ContextCaps, RowsBeyondTheCapAreCountedNotShown) {
  const notification::context out = notification::cap_context(context_of({table_of("t", 2, 20), table_of("u", 2, 21), table_of("v", 2, 75)}));
  ASSERT_EQ(out.tables.size(), 3u);
  EXPECT_EQ(out.tables[0].rows.size(), 20u);
  EXPECT_EQ(out.tables[0].more, 0u);
  EXPECT_EQ(out.tables[1].rows.size(), 20u);
  EXPECT_EQ(out.tables[1].more, 1u);
  EXPECT_EQ(out.tables[2].rows.size(), 20u);
  EXPECT_EQ(out.tables[2].more, 55u);
  // A table that lost rows says so itself; nothing else is missing.
  EXPECT_FALSE(out.truncated);
}

TEST(ContextCaps, RowsTheProducerAlreadyLeftOutAreCountedToo) {
  notification::context in = context_of({table_of("t", 1, 25)});
  in.tables[0].more = 4;
  EXPECT_EQ(notification::cap_context(in).tables[0].more, 9u);
}

TEST(ContextCaps, TablesBeyondTheCapAreDroppedAndThatIsSaid) {
  std::vector<notification::context_table> tables;
  for (int i = 0; i < 10; ++i) tables.push_back(table_of("t" + std::to_string(i), 1, 1));
  EXPECT_FALSE(notification::cap_context(context_of(tables)).truncated);
  tables.push_back(table_of("t10", 1, 1));
  const notification::context out = notification::cap_context(context_of(tables));
  ASSERT_EQ(out.tables.size(), 10u);
  EXPECT_EQ(out.tables.back().name, "t9");
  EXPECT_TRUE(out.truncated);
}

TEST(ContextCaps, ColumnsBeyondTheCapGoWithTheirCells) {
  EXPECT_FALSE(notification::cap_context(context_of({table_of("t", 12, 2)})).truncated);
  const notification::context out = notification::cap_context(context_of({table_of("t", 13, 2)}));
  ASSERT_EQ(out.tables.size(), 1u);
  EXPECT_EQ(out.tables[0].columns.size(), 12u);
  EXPECT_EQ(out.tables[0].columns.back(), "c11");
  for (const auto &row : out.tables[0].rows) EXPECT_EQ(row.size(), 12u);
  EXPECT_TRUE(out.truncated);
}

TEST(ContextCaps, ARowIsAsWideAsTheTable) {
  notification::context in = context_of({table_of("t", 3, 0)});
  in.tables[0].rows.push_back({"only one"});
  in.tables[0].rows.push_back({"a", "b", "c", "one too many"});
  const notification::context out = notification::cap_context(in);
  ASSERT_EQ(out.tables[0].rows.size(), 2u);
  EXPECT_EQ(out.tables[0].rows[0], (std::vector<std::string>{"only one", "", ""}));
  EXPECT_EQ(out.tables[0].rows[1], (std::vector<std::string>{"a", "b", "c"}));
}

TEST(ContextCaps, ALongCellIsCutToTwoHundredBytesWithAnEllipsis) {
  const notification::context out =
      notification::cap_context(context_of({table_of("t", 1, 1, std::string(200, 'a')), table_of("u", 1, 1, std::string(201, 'a'))}));
  EXPECT_EQ(out.tables[0].rows[0][0], std::string(200, 'a'));
  EXPECT_EQ(out.tables[1].rows[0][0], std::string(197, 'a') + "...");
  // Cutting a cell is said in the cell.
  EXPECT_FALSE(out.truncated);
}

TEST(ContextCaps, ACellIsCutBetweenCharactersNotInsideOne) {
  // 100 two-byte characters and one more: 197 bytes would end inside the
  // 99th, so it goes.
  std::string cell;
  for (int i = 0; i < 101; ++i) cell += "\xC3\xA5";
  const std::string cut = notification::cap_context(context_of({table_of("t", 1, 1, cell)})).tables[0].rows[0][0];
  EXPECT_EQ(cut.size(), 196u + 3u);
  EXPECT_EQ(cut.substr(0, 196), cell.substr(0, 196));
  EXPECT_EQ(cut.substr(196), "...");
  // Three- and four-byte characters likewise.
  for (const std::string ch : {"\xE2\x82\xAC", "\xF0\x9F\x98\x80"}) {
    std::string text;
    while (text.size() <= 200) text += ch;
    const std::string c = notification::context_detail::cell_text(text, 200);
    EXPECT_LE(c.size(), 200u);
    EXPECT_EQ((c.size() - 3) % ch.size(), 0u) << "cut inside a character of " << ch.size() << " bytes";
  }
}

TEST(ContextCaps, ACellIsOneLine) {
  notification::context in = context_of({table_of("t\r\nu", 1, 1, "one\r\ntwo\tthree\x7F")});
  in.tables[0].title = "a\nb";
  in.tables[0].columns[0] = "c\n0";
  const notification::context out = notification::cap_context(in);
  EXPECT_EQ(out.tables[0].rows[0][0], "one  two three ");
  EXPECT_EQ(out.tables[0].name, "t  u");
  EXPECT_EQ(out.tables[0].title, "a b");
  EXPECT_EQ(out.tables[0].columns[0], "c 0");
}

TEST(ContextCaps, TheWholeContextStaysUnderItsSizeCap) {
  // Ten tables of twenty rows of twelve cells of two hundred bytes are near
  // half a megabyte: the size cap ends it long before.
  std::vector<notification::context_table> tables;
  for (int i = 0; i < 10; ++i) tables.push_back(table_of("t" + std::to_string(i), 12, 20, std::string(200, 'a')));
  const notification::context out = notification::cap_context(context_of(tables));
  EXPECT_TRUE(out.truncated);
  ASSERT_FALSE(out.tables.empty());
  EXPECT_LT(out.tables.size(), 10u);
  std::size_t bytes = 0, rows = 0;
  for (const auto &t : out.tables) {
    for (const auto &row : t.rows) {
      ++rows;
      for (const auto &cell : row) bytes += cell.size();
    }
  }
  EXPECT_LE(bytes, 64u * 1024u);
  EXPECT_GT(bytes, 32u * 1024u) << "and it is used, not given up on";
  // The table the cap ended says how many of its rows are missing.
  const notification::context_table &last = out.tables.back();
  EXPECT_EQ(last.rows.size() + last.more, 20u);
  EXPECT_GT(last.more, 0u);
  EXPECT_EQ(rows, (out.tables.size() - 1) * 20 + last.rows.size());
}

TEST(ContextCaps, TheSizeCapCountsWhatHtmlMakesOfACell) {
  // A cell of ampersands is five times its size once it is escaped.
  notification::context_limits limits;
  limits.total_bytes = 4096;
  const notification::context plain = notification::cap_context(context_of({table_of("t", 1, 20, std::string(100, 'a'))}), limits);
  const notification::context hostile = notification::cap_context(context_of({table_of("t", 1, 20, std::string(100, '&'))}), limits);
  EXPECT_EQ(plain.tables[0].rows.size(), 20u);
  EXPECT_FALSE(plain.truncated);
  EXPECT_LT(hostile.tables[0].rows.size(), 8u);
  EXPECT_TRUE(hostile.truncated);
}

TEST(ContextCaps, ATableThatDoesNotFitAtAllIsDropped) {
  notification::context_limits limits;
  limits.total_bytes = 700;
  const notification::context out = notification::cap_context(context_of({table_of("t", 1, 1), table_of("u", 1, 1)}), limits);
  ASSERT_EQ(out.tables.size(), 1u);
  EXPECT_EQ(out.tables[0].name, "t");
  EXPECT_TRUE(out.truncated);
}

TEST(ContextText, ColumnsAreAlignedAndNothingTrailsTheLastOne) {
  notification::context_table t;
  t.columns = {"name", "pid", "cpu (percent)"};
  t.rows = {{"acme-indexer", "4711", "87.5"}, {"sh", "9", ""}, {"bl\xC3\xA5", "10", "1"}};
  EXPECT_EQ(notification::context_table_text(t),
            "  name          pid   cpu (percent)\n"
            "  acme-indexer  4711  87.5\n"
            "  sh            9\n"
            "  bl\xC3\xA5           10    1");
}

TEST(ContextText, ALongCellDoesNotWidenItsWholeColumn) {
  notification::context_table t;
  t.columns = {"path", "n"};
  t.rows = {{std::string(60, 'p'), "1"}, {"short", "2"}};
  EXPECT_EQ(notification::context_table_text(t),
            "  path                              n\n"
            "  " +
                std::string(60, 'p') +
                "  1\n"
                "  short                             2");
}

TEST(ContextText, ATableWithoutRowsSaysSo) {
  notification::context_table t;
  t.columns = {"name"};
  EXPECT_EQ(notification::context_table_text(t), "  (no rows)");
}

// --- The context in the document ---------------------------------------------

namespace {
notification::context sample_context() {
  notification::context c;
  c.captured = "2026-12-15 09:59:58";
  notification::context_table top;
  top.name = "processes.top_cpu";
  top.title = "Processes using the most CPU";
  top.columns = {"name", "cpu (percent)"};
  top.rows = {{"acme-indexer", "87.5"}, {"<b>sh</b>", "3"}};
  top.more = 8;
  notification::context_table services;
  services.name = "services.problems";
  services.title = "Services in trouble";
  services.columns = {"name", "state"};
  c.tables = {top, services};
  return c;
}
}  // namespace

TEST(NotificationDocument, WithoutContextTheDocumentSaysSo) {
  const mustache::value doc = drive_document();
  EXPECT_EQ(mustache::render("{{#has_context}}yes{{/has_context}}{{^has_context}}no{{/has_context}}[{{#context.tables}}t{{/context.tables}}]", doc), "no[]");
  // An empty context is none.
  const notification::context nothing;
  const mustache::value empty = notification::build_document(drive_result(), "web01", "now", notification::state(), &nothing);
  EXPECT_EQ(mustache::render("{{#has_context}}yes{{/has_context}}{{^has_context}}no{{/has_context}}", empty), "no");
}

TEST(NotificationDocument, TheContextIsTablesOfNamesColumnsAndRows) {
  const notification::context c = sample_context();
  const mustache::value doc = notification::build_document(drive_result(), "web01", "now", notification::state(), &c);
  mustache::options text;
  text.escape = nullptr;
  EXPECT_EQ(mustache::render("{{#has_context}}{{context.captured}}{{#context.tables}}\n"
                             "{{name}}|{{title}}|{{#columns}}[{{.}}]{{/columns}}|{{#rows}}({{#.}}<{{.}}>{{/.}}){{/rows}}|"
                             "{{#empty}}empty{{/empty}}{{^empty}}rows{{/empty}}|{{#more}}+{{more}}{{/more}}{{^more}}all{{/more}}"
                             "{{/context.tables}}\n{{#context.truncated}}cut{{/context.truncated}}{{^context.truncated}}whole{{/context.truncated}}"
                             "{{/has_context}}",
                             doc, text),
            "2026-12-15 09:59:58\n"
            "processes.top_cpu|Processes using the most CPU|[name][cpu (percent)]|(<acme-indexer><87.5>)(<<b>sh</b>><3>)|rows|+8\n"
            "services.problems|Services in trouble|[name][state]||empty|all\n"
            "whole");
  EXPECT_EQ(mustache::render("{{#context.tables}}{{text}}\n{{/context.tables}}", doc, text),
            "  name          cpu (percent)\n"
            "  acme-indexer  87.5\n"
            "  <b>sh</b>     3\n"
            "  (no rows)\n");
}

TEST(NotificationDocument, ACellIsEscapedWhereTheTemplateIsHtml) {
  const notification::context c = sample_context();
  const mustache::value doc = notification::build_document(drive_result(), "web01", "now", notification::state(), &c);
  const std::string html = mustache::render("{{#context.tables}}{{#rows}}{{#.}}<td>{{.}}</td>{{/.}}{{/rows}}{{/context.tables}}", doc);
  EXPECT_EQ(html, "<td>acme-indexer</td><td>87.5</td><td>&lt;b&gt;sh&lt;/b&gt;</td><td>3</td>");
}

TEST(NotificationDocument, TruncatedIsSaid) {
  notification::context c = sample_context();
  c.truncated = true;
  const mustache::value doc = notification::build_document(drive_result(), "web01", "now", notification::state(), &c);
  EXPECT_EQ(mustache::render("{{#context.truncated}}cut{{/context.truncated}}", doc), "cut");
}

TEST(NotificationDocument, AHeartbeatHasNoContext) {
  const notification::context c = sample_context();
  notification::state st;
  st.kind = "heartbeat";
  const mustache::value doc = notification::build_document(drive_result(), "web01", "now", st, &c);
  EXPECT_EQ(mustache::render("{{#has_context}}yes{{/has_context}}{{#context.tables}}t{{/context.tables}}", doc), "");
}
