// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "exporter_scrape.hpp"

#include <boost/chrono.hpp>
#include <cctype>
#include <net/http/client.hpp>
#include <str/utf8.hpp>

namespace exporters {

std::string safe_accept(const std::string &accept) {
  if (accept.empty() || accept.size() > 1024) return kDefaultAccept;
  for (const char c : accept) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u >= 0x7f) return kDefaultAccept;
  }
  // The protobuf exposition is binary and cannot be carried to the web
  // server, so it is never asked for: the entries naming it are left out and
  // the exporter answers with the best text format of what remains.
  std::string kept;
  std::size_t pos = 0;
  while (pos <= accept.size()) {
    std::size_t end = accept.find(',', pos);
    if (end == std::string::npos) end = accept.size();
    std::string entry = accept.substr(pos, end - pos);
    pos = end + 1;
    const std::size_t first = entry.find_first_not_of(" \t");
    if (first == std::string::npos) continue;
    entry.erase(0, first);
    std::string lower;
    for (const char c : entry) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (lower.compare(0, 31, "application/vnd.google.protobuf") == 0) continue;
    kept += (kept.empty() ? "" : ",") + entry;
  }
  return kept.empty() ? kDefaultAccept : kept;
}

long long count_series(const std::string &body) {
  long long count = 0;
  std::size_t pos = 0;
  while (pos < body.size()) {
    std::size_t end = body.find('\n', pos);
    if (end == std::string::npos) end = body.size();
    std::size_t first = pos;
    while (first < end && (body[first] == ' ' || body[first] == '\t' || body[first] == '\r')) ++first;
    if (first < end && body[first] != '#') ++count;
    pos = end + 1;
  }
  return count;
}

scrape_result scrape_http(const target_config &target, const std::string &accept) {
  scrape_result result;
  const auto started = boost::chrono::steady_clock::now();
  const auto elapsed = [&started]() {
    return static_cast<long long>(boost::chrono::duration_cast<boost::chrono::milliseconds>(boost::chrono::steady_clock::now() - started).count());
  };
  endpoint where;
  if (!parse_url(target.url, where, result.error)) return result;
  try {
    http::http_client_options options("http", "", "", "");
    options.timeout_seconds_ = target.timeout > 0 ? static_cast<unsigned int>(target.timeout) : 10;
    options.max_response_bytes_ = kMaxScrapeBytes;
    http::request request("GET", where.authority, where.path);
    request.add_header("Accept", safe_accept(accept));
    request.add_header("User-Agent", "NSClient++");
    http::simple_client client(options);
    // The strict fetch: a body cut short by an exporter that died mid-answer
    // is an error, not half a scrape passed on as a whole one.
    http::response response = client.fetch_strict(where.host, where.port, request);
    result.duration_ms = elapsed();
    if (response.status_code_ != 200) {
      result.error = "the exporter answered HTTP " + std::to_string(response.status_code_) +
                     (response.status_message_.empty() ? "" : " " + utf8::make_valid(response.status_message_));
      return result;
    }
    // The body travels to the web server as a protobuf string, which is
    // UTF-8 by definition - as is an exposition. One that is not is refused
    // here, by name, rather than failing to arrive.
    if (!utf8::is_valid(response.payload_)) {
      result.error = "the exporter answered with a body that is not UTF-8";
      return result;
    }
    const auto type = response.headers_.find("content-type");
    result.content_type = type == response.headers_.end() ? "text/plain; version=0.0.4" : type->second;
    result.body = std::move(response.payload_);
    result.ok = true;
    return result;
  } catch (const std::exception &e) {
    result.error = utf8::utf8_from_native(e.what());
  } catch (...) {
    result.error = "unknown error";
  }
  result.duration_ms = elapsed();
  return result;
}

}  // namespace exporters
