// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_network reports per-interface throughput. The cumulative byte/packet
// counters from /proc/net/dev are sampled once per second by the collector
// (realtime_thread) which computes the per-second rates; this file only renders
// the cached snapshot through the where-filter, mirroring check_network on
// Windows.

#include "check_network.h"

#include <boost/program_options.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/filter/total_row.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/format_functions.hpp>
#include <str/format.hpp>
#include <str/no_locale.hpp>

#include "realtime_thread.hpp"

namespace po = boost::program_options;

namespace network_check {

std::string network_interface::get_received_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(get_received(), context->get_number_format());
}
std::string network_interface::get_sent_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(get_sent(), context->get_number_format());
}
std::string network_interface::get_total_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(get_total(), context->get_number_format());
}

typedef network_interface filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

filter_obj_handler::filter_obj_handler() {
  registry_.add_string_var("name", &filter_obj::get_name, "Network interface name")
      .add_string_var("link_status", &filter_obj::get_status, "Link operational state (up/down/unknown)")
      .add_string_var("status", &filter_obj::get_status, "Deprecated alias for link_status (the name clashes with the generic status summary keyword).")
      .add_string_var("enabled", &filter_obj::get_enabled, "True if the interface link is up")
      .add_string_var("MAC", &filter_obj::get_mac, "The hardware (MAC) address");

  // Decimals, as a quiet interface has less than one packet a second. The text
  // is given because a bare double is cut to six digits.
  const auto value = [](double (filter_obj::*get)() const) {
    return [get](const std::shared_ptr<filter_obj> &obj) { return boost::optional<double>(((*obj).*get)()); };
  };
  const auto text = [](double (filter_obj::*get)() const) {
    return [get](const std::shared_ptr<filter_obj> &obj) { return str::no_locale::shortest(((*obj).*get)()); };
  };
  registry_.add_int_var("received", &filter_obj::get_received, "Bytes received per second")
      .add_int_perf("Bps", "", "_received")
      .add_int_var("sent", &filter_obj::get_sent, "Bytes sent per second")
      .add_int_perf("Bps", "", "_sent")
      .add_int_var("throughput", &filter_obj::get_total, "Bytes total (received + sent) per second")
      .add_int_perf("Bps")
      .add_int_var("total", &filter_obj::get_total, "Deprecated alias for throughput (the name clashes with the generic total summary keyword).")
      .add_int_perf("Bps")
      .add_optional_float_var("received_packets", value(&filter_obj::get_received_packets), text(&filter_obj::get_received_packets), "",
                              "Packets received per second")
      .add_optional_float_var("sent_packets", value(&filter_obj::get_sent_packets), text(&filter_obj::get_sent_packets), "", "Packets sent per second")
      .add_int_var("rx_errors", &filter_obj::get_rx_errors, "Cumulative receive errors since boot")
      .add_int_var("tx_errors", &filter_obj::get_tx_errors, "Cumulative transmit errors since boot")
      .add_int_var("rx_dropped", &filter_obj::get_rx_dropped, "Received packets dropped since boot")
      .add_int_var("tx_dropped", &filter_obj::get_tx_dropped, "Packets to send dropped since boot (always 0 on macOS, which does not count them)")
      .add_int_var("received_total", &filter_obj::get_received_total, "Bytes received since boot")
      .add_int_perf("B", "", "_received_total")
      .add_int_var("sent_total", &filter_obj::get_sent_total, "Bytes sent since boot")
      .add_int_perf("B", "", "_sent_total")
      .add_int_var("received_packets_total", &filter_obj::get_received_packets_total, "Packets received since boot")
      .add_int_var("sent_packets_total", &filter_obj::get_sent_packets_total, "Packets sent since boot")
      .add_int_var("errors_in", &filter_obj::get_errors_in, "Receive errors per second")
      .add_int_var("errors_out", &filter_obj::get_errors_out, "Transmit errors per second")
      .add_int_var("discards_in", &filter_obj::get_discards_in, "Received packets dropped per second")
      .add_int_var("discards_out", &filter_obj::get_discards_out, "Packets to send dropped per second")
      .add_int_var("is_total", parsers::where::type_bool, &filter_obj::get_is_total,
                   "1 on the record total=true adds (the sum of the interfaces), 0 on an interface");

  // Negotiated link speed and best-effort percent-of-link usage. Speed is
  // unreliable on virtual interfaces (reads 0); filter on speed_bps > 0 before
  // applying the usage_* percent thresholds.
  registry_.add_int_var("speed_bps", &filter_obj::get_speed_bps, "Link speed in bits/sec (0 when unknown, e.g. virtual interfaces)")
      .add_int_var("usage_in", &filter_obj::get_usage_in, "Percent of link speed used by received traffic (0 when speed unknown)")
      .add_int_perf("%", "", "_usage_in")
      .add_int_var("usage_out", &filter_obj::get_usage_out, "Percent of link speed used by sent traffic (0 when speed unknown)")
      .add_int_perf("%", "", "_usage_out")
      .add_int_var("usage_total", &filter_obj::get_usage_total, "Percent of link speed used by total traffic (0 when speed unknown)")
      .add_int_perf("%", "", "_usage_total");

  registry_.add_string_var_w_context("received_human", &filter_obj::get_received_human, "Bytes received per second (human readable, auto-scaled)")
      .add_string_var_w_context("sent_human", &filter_obj::get_sent_human, "Bytes sent per second (human readable, auto-scaled)")
      .add_string_var_w_context("total_human", &filter_obj::get_total_human, "Bytes total per second (human readable, auto-scaled)");

  // The *_human strings above auto-scale; these let a template or a threshold
  // pick the unit, e.g. `convert_bytes(throughput, 'MB') > 100` (#1392).
  parsers::where::format_functions::register_format_functions(registry_);
}

void check_network(std::shared_ptr<pdh_thread> collector, const PB::Commands::QueryRequestMessage::Request &request,
                   PB::Commands::QueryResponseMessage::Response *response) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  filter_type filter;
  filter_helper.add_options("throughput > 10000", "throughput > 100000", "", filter.get_filter_syntax(), "critical");
  filter_helper.add_short_threshold("throughput", modern_filter::shorthand::above, modern_filter::shorthand::unit_plain, "10000", "100000");
  filter_helper.add_syntax("${status}: ${list}", "${name} >${sent_human}/s <${received_human}/s", "${name}", "", "%(status): Network interfaces seem ok.");
  filter_helper.add_warmup_option();
  std::string total = "false";
  // clang-format off
  filter_helper.get_desc().add_options()
    ("total", po::value<std::string>(&total)->implicit_value("true")->default_value("false"),
     "Add up the interfaces the filter keeps: 'true' reports them and one more record named 'total', 'only' reports the total alone. "
     "Rates and counters are sums; the total has no link speed, so its usage_* are 0. "
     "A total of no interfaces is not reported: the check then answers with its empty state.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  modern_filter::total_row::mode total_mode;
  if (!modern_filter::total_row::parse_mode(total, total_mode)) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid total '" + total + "': expected true, false or only");
  }
  if (!filter_helper.build_filter(filter)) return;
  modern_filter::total_row::selector<filter_type> totals(total_mode, data.filter_string, "is_total = 1");
  std::string total_error;
  if (!totals.build(filter, data.debug, total_error)) return nscapi::protobuf::functions::set_response_bad(*response, total_error);

  if (!collector) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Network collector not initialized");
  }
  if (filter_helper.answer_unless_sampled(collector->network_status(), "network")) return;

  network_interface sum = make_total();
  for (const network_interface &v : collector->get_network()) {
    const std::shared_ptr<filter_obj> record(new filter_obj(v));
    if (totals.adds_up() && totals.selects(filter, record)) sum.add(v);
    if (totals.reports_records()) filter.match(record);
  }
  if (totals.has_total()) filter.match(std::make_shared<filter_obj>(sum));
  filter_helper.post_process(filter);
}

bool is_loopback_name(const std::string &name) {
  if (name.size() < 2 || name.compare(0, 2, "lo") != 0) return false;
  for (std::string::size_type i = 2; i < name.size(); ++i) {
    if (name[i] < '0' || name[i] > '9') return false;
  }
  return true;
}

bool metrics_total(const nics_type &data, network_interface &total) {
  // Two sums in one pass: the physical interfaces, and - for a host that has
  // none - everything but the loopback.
  network_interface physical = make_total();
  network_interface fallback = make_total();
  bool any_physical = false;
  bool any = false;
  for (const network_interface &v : data) {
    // An interface named `total` would publish `total.received` itself; the
    // sum is left out rather than published over it.
    if (v.name == "total") return false;
    if (is_loopback_name(v.name)) continue;
    fallback.add(v);
    any = true;
    if (v.physical) {
      physical.add(v);
      any_physical = true;
    }
  }
  if (!any) return false;
  total = any_physical ? physical : fallback;
  return true;
}

namespace {
// The three rates of one instance. Shared by the interfaces and their total
// so the two spell their families, help and type identically - they are one
// family on the OpenMetrics endpoint, told apart by the `nic` label.
void add_rates(const nscapi::metrics::instance_scope &nic, const network_interface &v) {
  // Rates, so no unit: a name ending in `_bytes` would say the sample is a
  // byte count, and `bytes per second` is not a unit OpenMetrics knows.
  nic.metric("received").help("Bytes received per second").gauge(v.get_received());
  nic.metric("sent").help("Bytes sent per second").gauge(v.get_sent());
  nic.metric("total").help("Bytes sent and received per second").gauge(v.get_total());
}

// The kernel's own counters, for rate(). An interface only: a sum falls when
// one of its interfaces goes away, which a reader takes for a restart, so the
// total has none.
void add_counters(const nscapi::metrics::instance_scope &nic, const network_interface &v) {
  nic.metric("received_bytes").help("Bytes received since boot").unit("bytes").counter(v.rx_bytes_total);
  nic.metric("sent_bytes").help("Bytes sent since boot").unit("bytes").counter(v.tx_bytes_total);
  nic.metric("received_packets").help("Packets received since boot").counter(v.rx_packets_total);
  nic.metric("sent_packets").help("Packets sent since boot").counter(v.tx_packets_total);
  nic.metric("rx_errors").help("Receive errors since boot").counter(v.rx_errors);
  nic.metric("tx_errors").help("Transmit errors since boot").counter(v.tx_errors);
  nic.metric("rx_dropped").help("Received packets dropped since boot").counter(v.rx_dropped);
  nic.metric("tx_dropped").help("Packets to send dropped since boot").counter(v.tx_dropped);
}
}  // namespace

void build_network_metrics(PB::Metrics::MetricsBundle *parent, const nics_type &data) {
  using namespace nscapi::metrics;

  PB::Metrics::MetricsBundle *bundle = parent->add_children();
  bundle->set_key("network");
  describe(bundle, "Traffic per network interface, sampled by the background collector");
  for (const network_interface &v : data) {
    const instance_scope nic = for_instance(bundle, v.name, "nic");
    add_rates(nic, v);
    nic.metric("status").help("Link state of the interface").info(v.status);
    add_counters(nic, v);
  }
  // system.network.total.*: added after the interfaces, so every key the
  // section had before keeps its place. Its label value is `total`, as the
  // CPU section's is (see core_label()). Only the rates: the link state is a
  // string that does not add up, and the sum has no speed.
  network_interface total;
  if (metrics_total(data, total)) add_rates(for_instance(bundle, "total", "nic"), total);
}

}  // namespace network_check
