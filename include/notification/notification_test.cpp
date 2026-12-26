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
