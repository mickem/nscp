// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The mail a target sends when it configures no template of its own: the
// same content twice, as text and as HTML. They are compiled in rather than
// installed as files so that a target with nothing but an address and a
// recipient always has something to send - there is no file to go missing
// and nothing for a package to forget.
//
// Both are Mustache templates over the notification document
// (notification/document.hpp), and both are reproduced in
// docs/samples/SMTPClient_submit_smtp_desc.md as the starting point for a
// template of one's own: keep the two in step.

namespace smtp_client {
namespace defaults {

// kind_title is NSClient++ for a target that sends every result (notify =
// all), which keeps the subject such a target has always sent, and PROBLEM,
// REMINDER, RECOVERY, CHANGE or REMOVED for one that sends only changes.
static const char *const subject = "[${kind_title}] ${alias} on ${host} is ${status}";

// A section tag alone on its line takes the line with it, which is why the
// loops are spelled one tag a line: the output has no blank lines for them.
//
// A `removed` mail has no result of its own: its status is UNKNOWN, it says
// what happened, and the output is the last one seen, labelled as such. Only
// one about an open incident (which has an `incident` to thread on) says
// that no recovery will come.
//
// The context (a target's `include context`) comes after the performance
// data, and a mail without one is what it was before there was any: every
// tag of the block is alone on its line. Its cells are printed with {{.}},
// never {{{.}}}: what a process is called is not ours to trust.
static const char *const text_template =
    "{{alias}} on {{host}} is {{status}}\n"
    "\n"
    "{{#is_removed}}\n"
    "This check has not reported for {{duration}} and is no longer tracked{{#incident}}: no recovery will be mailed for this "
    "incident{{/incident}}. If it should still be running, check its schedule.\n"
    "\n"
    "Last output seen{{#previous}}, when it was {{previous}}{{/previous}}:\n"
    "{{/is_removed}}\n"
    "{{output}}\n"
    "{{#since}}\n"
    "\n"
    "{{#previous}}Was {{previous}}; in{{/previous}}{{^previous}}In{{/previous}} this state since {{since}} ({{duration}}).\n"
    "{{/since}}\n"
    "{{#has_perf}}\n"
    "\n"
    "{{#lines}}\n"
    "{{#perf}}\n"
    "  {{alias}} = {{value}}{{unit}}{{#warn}}, warn {{warn}}{{warn_unit}}{{/warn}}{{#crit}}, crit {{crit}}{{crit_unit}}{{/crit}}\n"
    "{{/perf}}\n"
    "{{/lines}}\n"
    "{{/has_perf}}\n"
    "{{#has_context}}\n"
    "\n"
    "Diagnostics of the agent's machine{{#context.captured}}, taken {{context.captured}}{{/context.captured}}:\n"
    "{{#context.tables}}\n"
    "\n"
    "{{title}}\n"
    "{{text}}\n"
    "{{#more}}\n"
    "  and {{more}} more rows\n"
    "{{/more}}\n"
    "{{/context.tables}}\n"
    "{{#context.truncated}}\n"
    "\n"
    "(context truncated: not everything that was collected fits in a mail)\n"
    "{{/context.truncated}}\n"
    "{{/has_context}}\n"
    "\n"
    "-- \n"
    "NSClient++ on {{host}}, check \"{{command}}\", {{time}}\n";

// Styles are inline because mail clients drop <style> blocks, and the layout
// is tables because that is what they all render alike.
static const char *const html_template =
    "<div style=\"font-family:Segoe UI,Arial,sans-serif;font-size:14px;color:#222;max-width:720px\">\n"
    "  <div style=\"padding:12px 16px;color:#fff;font-size:16px;font-weight:600;background:"
    "{{#is_ok}}#2e7d32{{/is_ok}}{{#is_warning}}#ed6c02{{/is_warning}}{{#is_critical}}#c62828{{/is_critical}}{{#is_unknown}}#616161{{/is_unknown}}\">\n"
    "    {{alias}} on {{host}} is {{status}}\n"
    "  </div>\n"
    "  <table style=\"border-collapse:collapse;margin:12px 0\">\n"
    "    <tr><td style=\"padding:2px 12px 2px 0;color:#666\">Host</td><td>{{host}}</td></tr>\n"
    "    <tr><td style=\"padding:2px 12px 2px 0;color:#666\">Check</td><td>{{alias}} <span style=\"color:#888\">({{command}})</span></td></tr>\n"
    "    <tr><td style=\"padding:2px 12px 2px 0;color:#666\">Status</td><td>{{status}}</td></tr>\n"
    "{{#since}}\n"
    "    <tr><td style=\"padding:2px 12px 2px 0;color:#666\">Since</td><td>{{since}} ({{duration}}){{#previous}}, was {{previous}}{{/previous}}</td></tr>\n"
    "{{/since}}\n"
    "  </table>\n"
    "{{#is_removed}}\n"
    "  <p style=\"margin:0 0 12px\">This check has not reported for {{duration}} and is no longer tracked{{#incident}}: no recovery will be "
    "mailed for this incident{{/incident}}. If it should still be running, check its schedule.</p>\n"
    "  <div style=\"color:#666;margin:0 0 4px\">Last output seen{{#previous}}, when it was {{previous}}{{/previous}}:</div>\n"
    "{{/is_removed}}\n"
    "  <pre style=\"background:#f5f5f5;padding:10px;white-space:pre-wrap;margin:0 0 12px\">{{output}}</pre>\n"
    "{{#has_perf}}\n"
    "  <table style=\"border-collapse:collapse;font-size:13px\">\n"
    "    <tr style=\"text-align:left;color:#666\"><th style=\"padding:2px 12px 2px 0\">Metric</th><th style=\"padding:2px 12px 2px 0\">Value</th>"
    "<th style=\"padding:2px 12px 2px 0\">Warn</th><th>Crit</th></tr>\n"
    "{{#lines}}\n"
    "{{#perf}}\n"
    "    <tr><td style=\"padding:2px 12px 2px 0\">{{alias}}</td><td style=\"padding:2px 12px 2px 0\">{{value}}{{unit}}</td>"
    "<td style=\"padding:2px 12px 2px 0\">{{#warn}}{{warn}}{{warn_unit}}{{/warn}}</td><td>{{#crit}}{{crit}}{{crit_unit}}{{/crit}}</td></tr>\n"
    "{{/perf}}\n"
    "{{/lines}}\n"
    "  </table>\n"
    "{{/has_perf}}\n"
    "{{#has_context}}\n"
    "  <div style=\"margin:16px 0 0;color:#666\">Diagnostics of the agent's machine{{#context.captured}}, taken "
    "{{context.captured}}{{/context.captured}}</div>\n"
    "{{#context.tables}}\n"
    "  <div style=\"margin:12px 0 4px;font-weight:600\">{{title}}</div>\n"
    "{{#empty}}\n"
    "  <div style=\"color:#666;font-size:13px\">(no rows)</div>\n"
    "{{/empty}}\n"
    "{{^empty}}\n"
    "  <table style=\"border-collapse:collapse;font-size:13px\">\n"
    "    <tr style=\"text-align:left;color:#666\">{{#columns}}<th style=\"padding:2px 12px 2px 0\">{{.}}</th>{{/columns}}</tr>\n"
    "{{#rows}}\n"
    "    <tr>{{#.}}<td style=\"padding:2px 12px 2px 0\">{{.}}</td>{{/.}}</tr>\n"
    "{{/rows}}\n"
    "  </table>\n"
    "{{/empty}}\n"
    "{{#more}}\n"
    "  <div style=\"color:#666;font-size:13px\">and {{more}} more rows</div>\n"
    "{{/more}}\n"
    "{{/context.tables}}\n"
    "{{#context.truncated}}\n"
    "  <div style=\"margin-top:12px;color:#666;font-size:13px\">(context truncated: not everything that was collected fits in a mail)</div>\n"
    "{{/context.truncated}}\n"
    "{{/has_context}}\n"
    "  <div style=\"margin-top:16px;color:#999;font-size:12px\">NSClient++ on {{host}}, {{time}}</div>\n"
    "</div>\n";

// --- The heartbeat ---------------------------------------------------------
//
// A heartbeat (kind heartbeat) is about the target, not one check, and has
// a subject and templates of its own: a target's `heartbeat subject`,
// `heartbeat template file` and `heartbeat text template file`, and these
// when it sets none. Its document is the heartbeat fields (summary, open[],
// ...; notification/document.hpp) with host, time and the status flags.

// [Heartbeat] NSClient++ on web01: 12 checks, 1 problem
static const char *const heartbeat_subject = "[${kind_title}] NSClient++ on ${host}: ${summary}";

static const char *const heartbeat_text_template =
    "NSClient++ on {{host}} is running: {{summary}}.\n"
    "\n"
    "{{#has_open}}\n"
    "Open problems:\n"
    "{{#open}}\n"
    "  {{alias}} is {{status}}{{#since}} since {{since}} ({{duration}}){{/since}}\n"
    "{{/open}}\n"
    "{{#more}}\n"
    "  and {{more}} more\n"
    "{{/more}}\n"
    "{{/has_open}}\n"
    "{{^has_open}}\n"
    "No check has a problem open.\n"
    "{{/has_open}}\n"
    "\n"
    "A heartbeat is mailed every {{every}} while the agent runs. If one does not arrive, the agent is not running or cannot reach "
    "the mail server.\n"
    "\n"
    "-- \n"
    "NSClient++ on {{host}}, {{time}}\n";

// The title is coloured by the heartbeat's status: OK with nothing open, the
// worst open status otherwise.
static const char *const heartbeat_html_template =
    "<div style=\"font-family:Segoe UI,Arial,sans-serif;font-size:14px;color:#222;max-width:720px\">\n"
    "  <div style=\"padding:12px 16px;color:#fff;font-size:16px;font-weight:600;background:"
    "{{#is_ok}}#2e7d32{{/is_ok}}{{#is_warning}}#ed6c02{{/is_warning}}{{#is_critical}}#c62828{{/is_critical}}{{#is_unknown}}#616161{{/is_unknown}}\">\n"
    "    NSClient++ on {{host}} is running: {{summary}}\n"
    "  </div>\n"
    "{{#has_open}}\n"
    "  <table style=\"border-collapse:collapse;margin:12px 0\">\n"
    "    <tr style=\"text-align:left;color:#666\"><th style=\"padding:2px 12px 2px 0\">Open problem</th>"
    "<th style=\"padding:2px 12px 2px 0\">Status</th><th>Since</th></tr>\n"
    "{{#open}}\n"
    "    <tr><td style=\"padding:2px 12px 2px 0\">{{alias}}</td><td style=\"padding:2px 12px 2px 0\">{{status}}</td>"
    "<td>{{#since}}{{since}} ({{duration}}){{/since}}</td></tr>\n"
    "{{/open}}\n"
    "{{#more}}\n"
    "    <tr><td colspan=\"3\" style=\"padding:2px 12px 2px 0;color:#666\">and {{more}} more</td></tr>\n"
    "{{/more}}\n"
    "  </table>\n"
    "{{/has_open}}\n"
    "{{^has_open}}\n"
    "  <p style=\"margin:12px 0\">No check has a problem open.</p>\n"
    "{{/has_open}}\n"
    "  <p style=\"margin:0 0 12px;color:#666\">A heartbeat is mailed every {{every}} while the agent runs. If one does not arrive, the "
    "agent is not running or cannot reach the mail server.</p>\n"
    "  <div style=\"margin-top:16px;color:#999;font-size:12px\">NSClient++ on {{host}}, {{time}}</div>\n"
    "</div>\n";

}  // namespace defaults
}  // namespace smtp_client
