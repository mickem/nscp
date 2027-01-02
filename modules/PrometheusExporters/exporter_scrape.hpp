// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <string>

#include "exporter_config.hpp"

namespace exporters {

// The largest body a scrape accepts. windows_exporter with every collector on
// a busy host is a few MiB; this is well above that and well below what hurts
// when it is held in memory three times on its way to the scraper.
const std::size_t kMaxScrapeBytes = 16u * 1024u * 1024u;

// What a scraper is sent when it names no format of its own: what Prometheus
// itself asks an exporter for.
const char *const kDefaultAccept = "application/openmetrics-text;version=1.0.0,text/plain;version=0.0.4;q=0.5,*/*;q=0.1";

struct scrape_result {
  // True when the exporter answered 200 with a body that can be passed on.
  bool ok = false;
  // The Content-Type the exporter answered with, which says which of the two
  // exposition formats the body is in.
  std::string content_type;
  std::string body;
  // Why it failed, when it did.
  std::string error;
  long long duration_ms = 0;
};

typedef std::function<scrape_result(const target_config &, const std::string &accept)> scraper;

// Fetch an exporter's metrics over HTTP. Never throws: a failure is a result.
scrape_result scrape_http(const target_config &target, const std::string &accept);

// The Accept header to send the exporter for the one a scraper sent the
// agent: the scraper's own when it is an ordinary header value, the default
// otherwise. The value goes on a request line the agent writes, so anything
// that could end that line is not passed on.
std::string safe_accept(const std::string &accept);

// How many lines of an answer are neither blank nor comments. What
// check_exporter reports as `lines`: the body is not parsed, so this is a
// measure of how much came back and not of whether it is a valid exposition.
long long count_lines(const std::string &body);

}  // namespace exporters
