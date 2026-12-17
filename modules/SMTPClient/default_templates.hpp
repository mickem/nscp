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

static const char *const subject = "[NSClient++] ${alias} on ${host} is ${status}";

// A section tag alone on its line takes the line with it, which is why the
// loops are spelled one tag a line: the output has no blank lines for them.
static const char *const text_template =
    "{{alias}} on {{host}} is {{status}}\n"
    "\n"
    "{{output}}\n"
    "{{#has_perf}}\n"
    "\n"
    "{{#lines}}\n"
    "{{#perf}}\n"
    "  {{alias}} = {{value}}{{unit}}{{#warn}}, warn {{warn}}{{warn_unit}}{{/warn}}{{#crit}}, crit {{crit}}{{crit_unit}}{{/crit}}\n"
    "{{/perf}}\n"
    "{{/lines}}\n"
    "{{/has_perf}}\n"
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
    "  </table>\n"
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
    "  <div style=\"margin-top:16px;color:#999;font-size:12px\">NSClient++ on {{host}}, {{time}}</div>\n"
    "</div>\n";

}  // namespace defaults
}  // namespace smtp_client
