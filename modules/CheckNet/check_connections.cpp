// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_connections.h"

#include <boost/algorithm/string.hpp>
#include <boost/program_options.hpp>
#include <map>
#include <memory>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <string>
#include <vector>

#include "check_connections_internal.hpp"

namespace po = boost::program_options;

namespace check_net {
namespace check_connections_filter {

filter_obj_handler::filter_obj_handler() {
  registry_.add_string_var("protocol", &filter_obj::get_protocol, "Protocol of this bucket (tcp, tcp6, udp, udp6, total)");
  registry_.add_string_var("family", &filter_obj::get_family, "Address family (ipv4, ipv6, any)");
  registry_.add_string_var("state", &filter_obj::get_state, "TCP state name (ESTABLISHED, LISTEN, ...) or 'all'");
  registry_.add_int_var("connections", parsers::where::type_int, &filter_obj::get_count, "Number of connections matching this bucket");
  registry_.add_int_var("count", parsers::where::type_int, &filter_obj::get_count,
                        "Deprecated alias for connections (the name clashes with the generic count summary keyword).");
  registry_.add_int_var("total_connections", parsers::where::type_int, &filter_obj::get_total, "Total number of connections (only on the 'total' bucket)");
  registry_.add_int_var("total", parsers::where::type_int, &filter_obj::get_total,
                        "Deprecated alias for total_connections (the name clashes with the generic total summary keyword).");
  registry_.add_int_var("established", parsers::where::type_int, &filter_obj::get_established, "Number of TCP connections in ESTABLISHED state (total bucket)");
  registry_.add_int_var("listen", parsers::where::type_int, &filter_obj::get_listen, "Number of TCP sockets in LISTEN state (total bucket)");
  registry_.add_int_var("syn_sent", parsers::where::type_int, &filter_obj::get_syn_sent, "Number of TCP connections in SYN_SENT state (total bucket)");
  registry_.add_int_var("syn_recv", parsers::where::type_int, &filter_obj::get_syn_recv, "Number of TCP connections in SYN_RECV state (total bucket)");
  registry_.add_int_var("time_wait", parsers::where::type_int, &filter_obj::get_time_wait, "Number of TCP connections in TIME_WAIT state (total bucket)");
  registry_.add_int_var("close_wait", parsers::where::type_int, &filter_obj::get_close_wait, "Number of TCP connections in CLOSE_WAIT state (total bucket)");
  registry_.add_int_var("closing", parsers::where::type_int, &filter_obj::get_closing, "Number of TCP connections in CLOSING state (total bucket)");
  registry_.add_int_var("fin_wait", parsers::where::type_int, &filter_obj::get_fin_wait, "Number of TCP connections in FIN_WAIT* state (total bucket)");
  registry_.add_int_var("last_ack", parsers::where::type_int, &filter_obj::get_last_ack, "Number of TCP connections in LAST_ACK state (total bucket)");
  registry_.add_int_var("udp", parsers::where::type_int, &filter_obj::get_udp, "Number of UDP sockets (total bucket)");
}

}  // namespace check_connections_filter

namespace {

using check_connections_filter::filter_obj;

// Turn the platform reader's counts into the rows the filter sees: one per
// protocol, one per TCP state and the total. The same on every platform, so a
// reader only has to count.
void build_buckets(const check_connections_internal::connection_counts &counts, std::vector<std::shared_ptr<filter_obj> > &out) {
  auto add_proto = [&](const std::string &proto, const std::string &family, long long n) {
    auto o = std::make_shared<filter_obj>();
    o->protocol = proto;
    o->family = family;
    o->state = "all";
    o->count = n;
    out.push_back(o);
  };
  add_proto("tcp", "ipv4", counts.tcp4);
  add_proto("tcp6", "ipv6", counts.tcp6);
  add_proto("udp", "ipv4", counts.udp4);
  add_proto("udp6", "ipv6", counts.udp6);

  for (const auto &kv : counts.tcp_states) {
    auto o = std::make_shared<filter_obj>();
    o->protocol = "tcp";
    o->family = "any";
    o->state = kv.first;
    o->count = kv.second;
    out.push_back(o);
  }

  auto state = [&](const char *name) {
    const auto it = counts.tcp_states.find(name);
    return it == counts.tcp_states.end() ? 0LL : it->second;
  };
  auto total = std::make_shared<filter_obj>();
  total->protocol = "total";
  total->family = "any";
  total->state = "all";
  total->total = counts.tcp4 + counts.tcp6 + counts.udp4 + counts.udp6;
  total->count = total->total;
  total->udp = counts.udp4 + counts.udp6;
  total->established = state("ESTABLISHED");
  total->listen = state("LISTEN");
  total->syn_sent = state("SYN_SENT");
  total->syn_recv = state("SYN_RECV");
  total->time_wait = state("TIME_WAIT");
  total->close_wait = state("CLOSE_WAIT");
  total->closing = state("CLOSING");
  total->fin_wait = state("FIN_WAIT1") + state("FIN_WAIT2");
  total->last_ack = state("LAST_ACK");
  out.push_back(total);
}

bool collect_connections(std::vector<std::shared_ptr<filter_obj> > &out, std::string &error) {
  check_connections_internal::connection_counts counts;
  if (!check_connections_internal::read_connection_counts(counts, error)) return false;
  build_buckets(counts, out);
  return true;
}

}  // namespace

void check_connections(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  using check_connections_filter::filter;

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);

  filter f;
  filter_helper.add_options("total_connections > 1000", "total_connections > 2000", "protocol = 'total'", f.get_filter_syntax(), "ignored");
  filter_helper.add_short_threshold("total_connections", modern_filter::shorthand::above, modern_filter::shorthand::unit_plain, "1000", "2000");
  filter_helper.add_syntax("${status}: ${list}", "${protocol}/${state}: ${connections}", "${protocol}_${state}", "No connection data", "%(status): %(list)");
  // Emit useful default performance data for the 'total' bucket so the check
  // graphs out of the box even without warn/crit thresholds.
  filter_helper.set_default_perf_config("extra(total;established;listen;syn_sent;syn_recv;time_wait;close_wait;closing;fin_wait;last_ack;udp)");

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(f)) return;

  std::vector<std::shared_ptr<filter_obj> > items;
  std::string err;
  if (!collect_connections(items, err)) {
    return nscapi::protobuf::functions::set_response_bad(*response, err);
  }

  for (const auto &o : items) f.match(o);

  filter_helper.post_process(f);
}

}  // namespace check_net
