// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_network.hpp"

#include <algorithm>
#include <boost/algorithm/string/replace.hpp>
#include <boost/program_options.hpp>
#include <boost/thread/locks.hpp>
#include <cctype>
#include <cstdint>
#include <map>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/filter/total_row.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/format_functions.hpp>
#include <parsers/where/node.hpp>
#include <set>
#include <str/format.hpp>
#include <str/no_locale.hpp>
#include <str/xtos.hpp>
#include <utility>
#include <vector>

namespace po = boost::program_options;

namespace network_check {

std::string helper::nif_query =
    "select NetConnectionID, MACAddress, Name, NetConnectionStatus, NetEnabled, Speed from Win32_NetworkAdapter where PhysicalAdapter=True and MACAddress <> "
    "null";
// Win32_PerfRawData counters are cumulative totals despite the "Persec" suffix.
// We use PerfRawData (not PerfFormattedData) so we can control the sampling interval
// and compute the per-second rate ourselves in read_prd().
std::string helper::prd_query =
    "select Name, BytesReceivedPersec, BytesSentPersec, BytesTotalPersec, PacketsReceivedUnicastPersec, PacketsReceivedNonUnicastPersec, "
    "PacketsSentUnicastPersec, PacketsSentNonUnicastPersec, PacketsReceivedErrors, "
    "PacketsOutboundErrors, PacketsReceivedDiscarded, PacketsOutboundDiscarded from Win32_PerfRawData_Tcpip_NetworkInterface";
std::string helper::prd_adapter_query =
    "select Name, BytesReceivedPersec, BytesSentPersec, BytesTotalPersec, PacketsReceivedUnicastPersec, PacketsReceivedNonUnicastPersec, "
    "PacketsSentUnicastPersec, PacketsSentNonUnicastPersec, PacketsReceivedErrors, "
    "PacketsOutboundErrors, PacketsReceivedDiscarded, PacketsOutboundDiscarded from Win32_PerfRawData_Tcpip_NetworkAdapter";

std::string helper::parse_nif_name(std::string name) { return name; }
std::string helper::parse_prd_name(std::string name) {
  boost::replace_all(name, "[", "(");
  boost::replace_all(name, "]", ")");
  boost::replace_all(name, "#", "_");
  boost::replace_all(name, "/", "_");
  boost::replace_all(name, "\\", "_");
  return name;
}

void network_interface::read_wna(wmi_impl::row r) {
  name = helper::parse_nif_name(r.get_string("Name"));
  NetConnectionID = r.get_string("NetConnectionID");
  MACAddress = r.get_string("MACAddress");
  NetConnectionStatus = r.get_string("NetConnectionStatus");
  NetEnabled = r.get_int("NetEnabled") == 0 ? "true" : "false";
  Speed = r.get_string("Speed");
  // Best-effort parse of the WMI Speed property into bits/sec. WMI returns
  // it as a stringified uint64 in most cases but virtual adapters often
  // report "Unknown" or empty. stox<>() throws on non-numeric input - we
  // catch and store 0, which is the "unknown" sentinel callers downstream
  // already handle (getUsage*Pct returns -1 when SpeedBps == 0).
  try {
    SpeedBps = Speed.empty() ? 0 : str::stox<long long>(Speed);
    if (SpeedBps < 0) SpeedBps = 0;
  } catch (...) {
    SpeedBps = 0;
  }
  has_nif = true;
}

namespace {
// Best-effort percent-of-link-speed. bytes/sec * 8 -> bits/sec, then * 100
// / speed. Returns 0 when the link speed is unknown - graphs and
// `<`-style alert rules behave naturally that way (a sentinel like -1
// would draw negative lines on dashboards and would also trip alert rules
// of the form `usage_total < threshold` on every unknown-speed interface).
// The downside: "speed unknown" looks the same as "genuinely idle". To
// distinguish them, filter on `speed_bps > 0` before applying any
// percent-based threshold. The doc for this check spells out which
// interface kinds report unknown speed (virtuals, some teams, wireless).
//
// Integer truncation is intentional: percent is reported as a whole
// number, matching how CPU/memory checks elsewhere in CheckSystem report.
long long compute_usage_pct(long long bytes_per_sec, long long speed_bps) {
  if (speed_bps <= 0) return 0;
  // Cap negative samples (which the rate calculation can briefly emit
  // around counter rollover) at 0 to avoid surprising negative
  // percentages.
  if (bytes_per_sec < 0) bytes_per_sec = 0;
  // *8 (bits) before /speed_bps to keep precision; *100 last.
  return (bytes_per_sec * 8 * 100) / speed_bps;
}
}  // namespace

long long network_interface::getUsageInPct() const { return compute_usage_pct(getBytesReceivedPersec(), SpeedBps); }
long long network_interface::getUsageOutPct() const { return compute_usage_pct(getBytesSentPersec(), SpeedBps); }
long long network_interface::getUsageTotalPct() const { return compute_usage_pct(getBytesTotalPersec(), SpeedBps); }

long long add_counters(const long long first, const long long second, const bool is_32_bit) {
  const long long sum = first + second;
  return is_32_bit ? static_cast<long long>(static_cast<std::uint32_t>(sum)) : sum;
}

void network_interface::read_prd(wmi_impl::row r, long long delta) {
  network_counters now;
  now.bytes_received = r.get_counter("BytesReceivedPersec");
  now.bytes_sent = r.get_counter("BytesSentPersec");
  now.bytes_total = r.get_counter("BytesTotalPersec");
  // The packets that got through, as on Linux. PacketsReceivedPersec has the
  // discarded ones in it as well.
  const auto packets = [&r](const char *unicast, const char *non_unicast) {
    return add_counters(r.get_counter(unicast), r.get_counter(non_unicast), r.is_32_bit(unicast) && r.is_32_bit(non_unicast));
  };
  now.packets_received = packets("PacketsReceivedUnicastPersec", "PacketsReceivedNonUnicastPersec");
  now.packets_sent = packets("PacketsSentUnicastPersec", "PacketsSentNonUnicastPersec");
  now.errors_received = r.get_counter("PacketsReceivedErrors");
  now.errors_sent = r.get_counter("PacketsOutboundErrors");
  now.discards_received = r.get_counter("PacketsReceivedDiscarded");
  now.discards_sent = r.get_counter("PacketsOutboundDiscarded");
  update_counters(now, delta);
  has_prd = true;
}

void network_interface::update_counters(const network_counters &now, const long long seconds) {
  const bool comparable = has_totals && seconds > 0;
  const auto rate = [comparable, seconds](const long long current, const long long previous) {
    return comparable && current >= previous ? static_cast<double>(current - previous) / static_cast<double>(seconds) : 0.0;
  };
  // Errors and discards are rare enough that one in an interval matters: any
  // at all is at least 1 per second, so that `errors_in > 0` sees it.
  const auto event_rate = [comparable, rate](const long long current, const long long previous) {
    return comparable && current > previous ? (std::max)(rate(current, previous), 1.0) : 0.0;
  };
  BytesReceivedPersec = rate(now.bytes_received, totals.bytes_received);
  BytesSentPersec = rate(now.bytes_sent, totals.bytes_sent);
  BytesTotalPersec = rate(now.bytes_total, totals.bytes_total);
  PacketsReceivedPersec = rate(now.packets_received, totals.packets_received);
  PacketsSentPersec = rate(now.packets_sent, totals.packets_sent);
  PacketsReceivedErrors = event_rate(now.errors_received, totals.errors_received);
  PacketsOutboundErrors = event_rate(now.errors_sent, totals.errors_sent);
  PacketsReceivedDiscarded = event_rate(now.discards_received, totals.discards_received);
  PacketsOutboundDiscarded = event_rate(now.discards_sent, totals.discards_sent);
  totals = now;
  has_totals = true;
}

void network_interface::build_metrics(PB::Metrics::MetricsBundle *section) const {
  using nscapi::metrics::describe;
  using nscapi::metrics::for_instance;
  using nscapi::metrics::instance_scope;
  section->set_key("network");
  describe(section, "Network adapters and their traffic, as reported by WMI");
  // The key and the label are both the WMI adapter description
  // ("Intel(R) Ethernet Connection I219-LM"), not the friendly connection
  // name - that is `NetConnectionID`, which rides along as a string of the
  // same info series. The key has always been the description, and a key may
  // not move.
  const instance_scope nic = for_instance(section, name, "nic");
  // The five WMI properties are strings, including Speed - they describe the
  // adapter rather than measure it, so they fold into the section's info
  // family instead of becoming samples.
  nic.metric("NetConnectionID").help("Name Windows shows for the connection").info(NetConnectionID);
  nic.metric("MACAddress").help("Hardware address of the adapter").info(MACAddress);
  nic.metric("NetConnectionStatus").help("Connection state Windows reports for the adapter").info(NetConnectionStatus);
  nic.metric("NetEnabled").help("Whether the adapter is enabled").info(NetEnabled);
  nic.metric("Speed").help("Negotiated link speed in bits per second, as WMI spells it").info(Speed);
  if (has_prd) build_rate_metrics(section);
  if (has_totals) {
    // The counters behind the rates, for rate(), under the names the same
    // counters have on Linux and macOS.
    nic.metric("received_bytes").help("Bytes received since boot").unit("bytes").counter(totals.bytes_received);
    nic.metric("sent_bytes").help("Bytes sent since boot").unit("bytes").counter(totals.bytes_sent);
    nic.metric("received_packets").help("Packets received since boot").counter(totals.packets_received);
    nic.metric("sent_packets").help("Packets sent since boot").counter(totals.packets_sent);
    nic.metric("rx_errors").help("Inbound packets that could not be received because of an error since boot").counter(totals.errors_received);
    nic.metric("tx_errors").help("Outbound packets that could not be sent because of an error since boot").counter(totals.errors_sent);
    nic.metric("rx_dropped").help("Inbound packets discarded since boot although no error was found").counter(totals.discards_received);
    nic.metric("tx_dropped").help("Outbound packets discarded since boot although no error was found").counter(totals.discards_sent);
  }
}

void network_interface::build_rate_metrics(PB::Metrics::MetricsBundle *section) const {
  using nscapi::metrics::for_instance;
  using nscapi::metrics::instance_scope;
  const instance_scope nic = for_instance(section, name, "nic");
  // Per-second rates, so no unit: the sample is a rate, not a byte or packet
  // count, and a `_bytes` suffix would say otherwise.
  nic.metric("BytesReceivedPersec").help("Bytes received per second").gauge(getBytesReceivedPersec());
  nic.metric("BytesSentPersec").help("Bytes sent per second").gauge(getBytesSentPersec());
  nic.metric("BytesTotalPersec").help("Bytes sent and received per second").gauge(getBytesTotalPersec());
  nic.metric("PacketsReceivedPersec").help("Packets received per second").gauge(getPacketsReceivedPersec());
  nic.metric("PacketsSentPersec").help("Packets sent per second").gauge(getPacketsSentPersec());
  // WMI hands these four over as running totals, but read_prd() has already
  // turned them into per-second rates like the five above - so they are
  // gauges, not counters, however much their names read like counts.
  nic.metric("PacketsReceivedErrors").help("Inbound packets per second that could not be received because of an error").gauge(getPacketsReceivedErrors());
  nic.metric("PacketsOutboundErrors").help("Outbound packets per second that could not be sent because of an error").gauge(getPacketsOutboundErrors());
  nic.metric("PacketsReceivedDiscarded").help("Inbound packets per second discarded although no error was found").gauge(getPacketsReceivedDiscarded());
  nic.metric("PacketsOutboundDiscarded").help("Outbound packets per second discarded although no error was found").gauge(getPacketsOutboundDiscarded());
}

std::vector<const network_interface *> metrics_adapters(const nics_type &data) {
  // The collector reports one entry per (adapter, WMI source): an adapter
  // that Win32_NetworkAdapter knows about is carried in both the `interface`
  // and the `adapter` list, which is what `check_network mode=` picks
  // between. Both spell the metric key `<adapter>.<field>`, so publishing
  // both publishes one adapter twice - the JSON views keep whichever came
  // first and drop the other silently, and the OpenMetrics renderer reports
  // one "another metric already claimed that name" error per field on every
  // single snapshot. Publish one entry per adapter - the first, which is
  // exactly the one those views were already showing, except where it
  // carries no counters and its twin does. The two perf classes name an
  // adapter differently, so one of them having no row for it is the normal
  // case, and publishing the metadata-only copy would hide readings the agent
  // has taken.
  std::map<std::string, const network_interface *> chosen;
  std::vector<std::string> order;
  for (const network_interface &v : data) {
    const std::map<std::string, const network_interface *>::iterator it = chosen.find(v.get_name());
    if (it == chosen.end()) {
      chosen[v.get_name()] = &v;
      order.push_back(v.get_name());
    } else if (!it->second->has_prd && v.has_prd) {
      it->second = &v;
    }
  }
  std::vector<const network_interface *> out;
  for (const std::string &name : order) out.push_back(chosen[name]);
  return out;
}

bool is_loopback_adapter(const std::string &name) {
  std::string lower = name;
  for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return lower.find("loopback") != std::string::npos;
}

bool metrics_total(const std::vector<const network_interface *> &adapters, network_interface &total) {
  network_interface sum = make_total();
  sum.has_prd = true;
  bool any = false;
  // The teams the members name: a team's own adapter carries the traffic its
  // members have already counted.
  std::set<std::string> teams;
  for (const network_interface *v : adapters) {
    if (!v->team.empty()) teams.insert(v->team);
  }
  for (const network_interface *v : adapters) {
    // An adapter named `total` would publish `total.BytesReceivedPersec`
    // itself; the sum is left out rather than published over it.
    if (v->get_name() == "total") return false;
    // Only an adapter Win32_NetworkAdapter lists as physical (has_nif) and
    // that has counters. A row with counters alone is one the perf class
    // named on its own: the team aggregate, or a second spelling of an
    // adapter already in the list - both would add bytes a second time. The
    // price is an adapter whose perf name matches nothing: it is left out of
    // the total rather than risked twice.
    if (!v->has_nif || !v->has_prd) continue;
    // A loopback carries traffic that never leaves the host.
    if (is_loopback_adapter(v->get_name())) continue;
    // The team's own adapter, where Windows lists that as physical too.
    if (v->team.empty() && (teams.count(v->NetConnectionID) != 0 || teams.count(v->get_name()) != 0)) continue;
    sum.add(*v);
    any = true;
  }
  if (!any) return false;
  total = sum;
  return true;
}

void network_data::query_nif(netmap_type &netmap, HANDLE abort_event) {
  wmi_impl::query wmiQuery1(helper::nif_query, "root\\cimv2", "", "");
  wmi_impl::row_enumerator row = wmiQuery1.execute(abort_event);
  while (row.has_next()) {
    wmi_impl::row r = row.get_next();
    std::string name = helper::parse_nif_name(r.get_string("Name"));
    netmap_type::iterator it = netmap.find(name);
    if (it == netmap.end()) {
      network_interface nif;
      nif.read_wna(r);
      netmap[nif.name] = nif;
    } else {
      it->second.read_wna(r);
    }
  }
  std::string keys;
  for (const netmap_type::value_type &v : netmap) {
    str::format::append_list(keys, v.first);
  }
}

void network_data::query_prd(netmap_type &netmap, long long delta, const std::string &query, bool allow_insert, HANDLE abort_event) {
  wmi_impl::query wmiQuery(query, "root\\cimv2", "", "");
  wmi_impl::row_enumerator row = wmiQuery.execute(abort_event);
  while (row.has_next()) {
    wmi_impl::row r = row.get_next();
    std::string name = helper::parse_prd_name(r.get_string("Name"));
    netmap_type::iterator it = netmap.find(name);
    if (it == netmap.end()) {
      if (!allow_insert) continue;
      // Synthesise an entry for a perfraw row with no Win32_NetworkAdapter match
      // (the team aggregate case). Metadata fields stay empty; counters are read.
      network_interface nif;
      nif.name = name;
      nif.read_prd(r, delta);
      netmap[name] = nif;
    } else {
      it->second.read_prd(r, delta);
    }
  }
}

void network_data::query_team(netmap_type &if_netmap, netmap_type &ad_netmap, HANDLE abort_event) {
  if (!fetch_team_) return;
  // member interface name -> (team name, raw operational status)
  std::map<std::string, std::pair<std::string, std::string> > members;
  try {
    wmi_impl::query q("select Name, Team, OperationalStatus from MSFT_NetLbfoTeamMember", "root\\StandardCimv2", "", "");
    wmi_impl::row_enumerator row = q.execute(abort_event);
    while (row.has_next()) {
      wmi_impl::row r = row.get_next();
      members[r.get_string("Name")] = std::make_pair(r.get_string("Team"), str::xtos(r.get_int("OperationalStatus")));
    }
  } catch (const wmi_impl::wmi_exception &) {
    // The LBFO WMI provider / ROOT\StandardCimv2 namespace is absent on many
    // systems (client SKUs, older Windows) and having no teams is not an error.
    // Disable so we don't pay the failed query on every fetch; leave team fields empty.
    fetch_team_ = false;
    return;
  }
  if (members.empty()) return;
  // MSFT_NetLbfoTeamMember.Name is the member adapter's connection/friendly
  // name, so match on NetConnectionID first, then fall back to the perf name.
  auto annotate = [&members](netmap_type &m) {
    for (netmap_type::value_type &v : m) {
      std::map<std::string, std::pair<std::string, std::string> >::const_iterator it = members.find(v.second.NetConnectionID);
      if (it == members.end()) it = members.find(v.second.name);
      if (it != members.end()) {
        v.second.team = it->second.first;
        v.second.team_status = it->second.second;
      }
    }
  };
  annotate(if_netmap);
  annotate(ad_netmap);
}

void network_data::fetch(const threads::stop_signal *stop) {
  if (!fetch_network_) return;
  const HANDLE abort_event = stop != nullptr ? stop->native_handle() : nullptr;

  nics_type tmp;
  // Two separate maps keyed by name: NetworkInterface and NetworkAdapter use
  // partially overlapping but non-identical names for the same physical NIC,
  // so we can't share a single map without one source overwriting the other.
  netmap_type if_netmap;
  netmap_type ad_netmap;
  boost::posix_time::ptime now = boost::posix_time::second_clock::local_time();
  boost::posix_time::ptime last;
  {
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for reading");
    last = last_;
    // Restore previous counter values so read_prd can compute deltas.
    for (const network_interface &v : nics_) {
      if (v.get_source() == "adapter") {
        ad_netmap[v.get_name()] = v;
      } else {
        if_netmap[v.get_name()] = v;
      }
    }
  }
  try {
    boost::posix_time::time_duration diff = now - last;
    long long delta = diff.total_seconds();

    // Win32_NetworkAdapter metadata applies to both perfraw sources, so we run
    // it once and merge into whichever map(s) end up holding a matching entry.
    query_nif(if_netmap, abort_event);
    for (const netmap_type::value_type &v : if_netmap) {
      netmap_type::iterator it = ad_netmap.find(v.first);
      if (it == ad_netmap.end()) {
        ad_netmap[v.first] = v.second;
      } else if (!it->second.has_nif && v.second.has_nif) {
        // Carry over metadata, preserve adapter-source counters.
        network_interface merged = v.second;
        merged.has_prd = it->second.has_prd;
        merged.totals = it->second.totals;
        merged.has_totals = it->second.has_totals;
        merged.BytesReceivedPersec = it->second.BytesReceivedPersec;
        merged.BytesSentPersec = it->second.BytesSentPersec;
        merged.BytesTotalPersec = it->second.BytesTotalPersec;
        merged.PacketsReceivedPersec = it->second.PacketsReceivedPersec;
        merged.PacketsSentPersec = it->second.PacketsSentPersec;
        merged.PacketsReceivedErrors = it->second.PacketsReceivedErrors;
        merged.PacketsOutboundErrors = it->second.PacketsOutboundErrors;
        merged.PacketsReceivedDiscarded = it->second.PacketsReceivedDiscarded;
        merged.PacketsOutboundDiscarded = it->second.PacketsOutboundDiscarded;
        it->second = merged;
      }
    }

    query_prd(if_netmap, delta, helper::prd_query, false, abort_event);
    // allow_insert=true so the team aggregate (no nif match) surfaces.
    if (fetch_adapter_) {
      try {
        query_prd(ad_netmap, delta, helper::prd_adapter_query, true, abort_event);
      } catch (const wmi_impl::wmi_exception &e) {
        if (e.get_code() != WBEM_E_INVALID_CLASS && e.get_code() != WBEM_E_NOT_FOUND) throw;
        // Pre-2012 Windows: no NetworkAdapter perf class. Keep reporting the
        // interface source and stop asking for the adapter one.
        fetch_adapter_ = false;
      }
    }

    // Best-effort NIC-team membership annotation (no-op / self-disabling when
    // the LBFO provider is unavailable).
    query_team(if_netmap, ad_netmap, abort_event);

    for (netmap_type::value_type &v : if_netmap) {
      if (!v.second.is_compleate()) continue;
      v.second.source = "interface";
      tmp.push_back(v.second);
    }
    for (netmap_type::value_type &v : ad_netmap) {
      if (!v.second.is_compleate()) continue;
      v.second.source = "adapter";
      tmp.push_back(v.second);
    }
  } catch (const wmi_impl::wmi_exception &e) {
    if (e.get_code() == WBEM_E_INVALID_QUERY || e.get_code() == WBEM_E_INVALID_CLASS) {
      fetch_network_ = false;
      throw nsclient::nsclient_exception("Failed to fetch network metrics, disabling...");
    }
    throw nsclient::nsclient_exception("Failed to fetch network metrics: " + e.reason());
  }
  {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!writeLock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for writing");
    nics_ = tmp;
    last_ = now;
  }
}

nics_type network_data::get() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for reading");
  return nics_;
}

namespace check {

typedef network_interface filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

filter_obj_handler::filter_obj_handler() {
  registry_.add_string_var("name", &filter_obj::get_name, "Network interface name")
      .add_string_var("net_connection_id", &filter_obj::get_NetConnectionID, "Network connection id")
      .add_string_var("MAC", &filter_obj::get_MACAddress, "The MAC address")
      .add_string_var("link_status", &filter_obj::get_NetConnectionStatus, "Network connection status")
      .add_string_var("status", &filter_obj::get_NetConnectionStatus,
                      "Deprecated alias for link_status (the name clashes with the generic status summary keyword).")
      .add_string_var("enabled", &filter_obj::get_NetEnabled, "True if the network interface is enabled")
      .add_string_var("speed", &filter_obj::get_Speed, "The network interface speed (raw WMI value, e.g. \"1000000000\" or \"Unknown\")")
      .add_string_var("source", &filter_obj::get_source, "WMI source: 'interface' or 'adapter'")
      .add_string_var("team", &filter_obj::get_team, "NIC team this adapter belongs to (empty if not a team member / LBFO unavailable)")
      .add_string_var("team_status", &filter_obj::get_team_status,
                      "Raw MSFT_NetLbfoTeamMember.OperationalStatus of this team member (empty if not a team member)");
  registry_.add_int_var("is_total", parsers::where::type_bool, &filter_obj::get_is_total,
                        "1 on the record total=true adds (the sum of the interfaces), 0 on an interface");

  // Byte-rate counters. `add_int_perf` is NOT a "register as perf"
  // shorthand - it chains onto the last-registered variable and marks
  // that one as also emitting a perf entry. So the pattern is
  // `add_int_var(...).add_int_perf("UOM")` per metric. Issue #329 #1: each
  // direction emits its own perf entry instead of being collapsed into a
  // single combined value. Unit "Bps" (bytes/sec) matches the underlying
  // counter; consumers that prefer bits-per-sec can multiply by 8.
  //
  // `throughput` is this check's primary metric and keeps the bare interface
  // name, which is the label it has always been graphed under; the other
  // directions carry their own suffix ('<iface>_received', ...). They all used
  // to share the bare name, which put several metrics in one series as soon as
  // two of them were referenced (#1392).
  registry_.add_int_var("received", &filter_obj::getBytesReceivedPersec, "Bytes received per second")
      .add_int_perf("Bps", "", "_received")
      .add_int_var("sent", &filter_obj::getBytesSentPersec, "Bytes sent per second")
      .add_int_perf("Bps", "", "_sent")
      .add_int_var("throughput", &filter_obj::getBytesTotalPersec, "Bytes total per second")
      .add_int_perf("Bps")
      .add_int_var("total", &filter_obj::getBytesTotalPersec, "Deprecated alias for throughput (the name clashes with the generic total summary keyword).")
      .add_int_perf("Bps");

  // Packet-rate, error-rate and discard-rate counters. All are per-second rates
  // derived from the cumulative Win32_PerfRawData_Tcpip counters, so a healthy
  // NIC reports ~0 errors/sec and any sustained rate (errors_in > 0, discards_out
  // > 0, ...) is an alertable signal. Each emits its own perf entry.
  // Distinct perf suffixes so co-referenced counters each get their own series
  // ('<iface>_packets_in', ...) instead of collapsing onto the shared ${name}
  // perf alias.
  // Decimals, as a quiet interface has less than one packet a second. The text
  // is given because a bare double is cut to six digits.
  const auto value = [](double (filter_obj::*get)() const) {
    return [get](const std::shared_ptr<filter_obj> &obj) { return boost::optional<double>(((*obj).*get)()); };
  };
  const auto text = [](double (filter_obj::*get)() const) {
    return [get](const std::shared_ptr<filter_obj> &obj) { return str::no_locale::shortest(((*obj).*get)()); };
  };
  registry_
      .add_optional_float_var("packets_in", value(&filter_obj::getPacketsReceivedPersec), text(&filter_obj::getPacketsReceivedPersec), "",
                              "Packets received per second")
      .add_float_perf("", "", "_packets_in")
      .add_optional_float_var("packets_out", value(&filter_obj::getPacketsSentPersec), text(&filter_obj::getPacketsSentPersec), "", "Packets sent per second")
      .add_float_perf("", "", "_packets_out")
      .add_int_var("errors_in", &filter_obj::getPacketsReceivedErrors, "Inbound packet errors per second")
      .add_int_perf("", "", "_errors_in")
      .add_int_var("errors_out", &filter_obj::getPacketsOutboundErrors, "Outbound packet errors per second")
      .add_int_perf("", "", "_errors_out")
      .add_int_var("discards_in", &filter_obj::getPacketsReceivedDiscarded, "Inbound packets discarded per second")
      .add_int_perf("", "", "_discards_in")
      .add_int_var("discards_out", &filter_obj::getPacketsOutboundDiscarded, "Outbound packets discarded per second")
      .add_int_perf("", "", "_discards_out");

  // The counters those rates are taken from, under the names check_network has
  // for them on Linux and macOS.
  registry_.add_int_var("received_total", &filter_obj::getReceivedTotal, "Bytes received since boot")
      .add_int_perf("B", "", "_received_total")
      .add_int_var("sent_total", &filter_obj::getSentTotal, "Bytes sent since boot")
      .add_int_perf("B", "", "_sent_total")
      .add_int_var("received_packets_total", &filter_obj::getReceivedPacketsTotal, "Packets received since boot")
      .add_int_perf("", "", "_received_packets_total")
      .add_int_var("sent_packets_total", &filter_obj::getSentPacketsTotal, "Packets sent since boot")
      .add_int_perf("", "", "_sent_packets_total")
      .add_int_var("rx_errors", &filter_obj::getRxErrors, "Inbound packet errors since boot")
      .add_int_perf("", "", "_rx_errors")
      .add_int_var("tx_errors", &filter_obj::getTxErrors, "Outbound packet errors since boot")
      .add_int_perf("", "", "_tx_errors")
      .add_int_var("rx_dropped", &filter_obj::getRxDropped, "Inbound packets discarded since boot")
      .add_int_perf("", "", "_rx_dropped")
      .add_int_var("tx_dropped", &filter_obj::getTxDropped, "Outbound packets discarded since boot")
      .add_int_perf("", "", "_tx_dropped");

  // Best-effort negotiated link speed (bits/sec). WMI's Speed property is
  // unreliable on virtual / wireless / NIC-team adapters - see the
  // SpeedBps field comment in check_network.hpp. Exposed as a where-engine
  // variable so users can filter on `speed_bps > 0` to gate "we know the
  // link rate" before applying percent thresholds. Deliberately NOT
  // marked as perf - it's metadata, not a time-series sample.
  registry_.add_int_var("speed_bps", &filter_obj::getSpeedBps,
                        "Negotiated link speed in bits/sec, parsed from the WMI Speed property. "
                        "BEST-EFFORT: 0 when the speed is Unknown/empty (virtual adapters, some teams). "
                        "Filter on speed_bps > 0 before relying on usage_in/out/total.");

  // Percent-usage variables, derived from speed_bps. Each returns -1 when
  // the link speed is unknown so the operator can distinguish "0% load"
  // from "we don't know the denominator". Same `add_int_var().add_int_perf()`
  // pattern as above so they show up in perfdata with UOM "%" by default;
  // descriptions repeat the best-effort caveat so the auto-generated
  // reference doc carries the warning to operators.
  registry_
      .add_int_var("usage_in", &filter_obj::getUsageInPct,
                   "Percent of negotiated link speed used by received traffic. "
                   "BEST-EFFORT: reads as 0 when speed is unknown - "
                   "filter on speed_bps > 0 to distinguish idle from unknown.")
      .add_int_perf("%", "", "_usage_in")
      .add_int_var("usage_out", &filter_obj::getUsageOutPct,
                   "Percent of negotiated link speed used by sent traffic. "
                   "BEST-EFFORT: reads as 0 when speed is unknown - "
                   "filter on speed_bps > 0 to distinguish idle from unknown.")
      .add_int_perf("%", "", "_usage_out")
      .add_int_var("usage_total", &filter_obj::getUsageTotalPct,
                   "Percent of negotiated link speed used by total traffic. "
                   "BEST-EFFORT: reads as 0 when speed is unknown - "
                   "filter on speed_bps > 0 to distinguish idle from unknown.")
      .add_int_perf("%", "", "_usage_total");

  // Human-readable byte-rate strings for use in detail-syntax templates
  // (issue #329 #3). Issued as `*_human` rather than touching `sent` /
  // `received` so perfdata stays numeric. format_byte_units auto-scales
  // to B/KB/MB/GB/... base-1024.
  registry_
      .add_string_var_w_context(
          "sent_human", [](auto obj, auto context) { return str::format::format_byte_units(obj->getBytesSentPersec(), context->get_number_format()); },
          "Bytes sent per second, formatted as a human-readable string (auto-scaled).")
      .add_string_var_w_context(
          "received_human", [](auto obj, auto context) { return str::format::format_byte_units(obj->getBytesReceivedPersec(), context->get_number_format()); },
          "Bytes received per second, formatted as a human-readable string (auto-scaled).")
      .add_string_var_w_context(
          "total_human", [](auto obj, auto context) { return str::format::format_byte_units(obj->getBytesTotalPersec(), context->get_number_format()); },
          "Bytes total per second, formatted as a human-readable string (auto-scaled).");

  // The *_human strings above auto-scale; these let a template or a threshold
  // pick the unit, e.g. `convert_bytes(total, 'MB') > 100` (#1392).
  parsers::where::format_functions::register_format_functions(registry_);
}

void check_network(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, nics_type nicdata) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  std::string mode = "interface";
  std::string total = "false";

  filter_type filter;
  filter_helper.add_options("throughput > 10000", "throughput > 100000", "", filter.get_filter_syntax(), "critical");
  filter_helper.add_short_threshold("throughput", modern_filter::shorthand::above, modern_filter::shorthand::unit_plain, "10000", "100000");
  // Default top-syntax now uses the human-readable byte-rate strings
  // (issue #329 #3) so operators see ">1.2 MB/s" instead of ">1234567 bps".
  // The raw byte-rate values are still available via `sent` / `received`
  // / `throughput` for filter expressions, and they're emitted as perfdata
  // automatically (issue #329 #1). For percent-of-link thresholds use
  // `usage_in` / `usage_out` / `usage_total` after gating on
  // `speed_bps > 0` (issue #329 #2).
  filter_helper.add_syntax("${status}: ${list}", "${name} >${sent_human}/s <${received_human}/s", "${name}", "", "%(status): Network interfaces seem ok.");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("mode", po::value<std::string>(&mode)->default_value("interface"),
     "Which WMI source to report from: 'interface' (default; Win32_PerfRawData_Tcpip_NetworkInterface, physical adapters only), "
     "'adapter' (Win32_PerfRawData_Tcpip_NetworkAdapter, includes NIC team aggregates), or 'both' (every interface reported under both sources)")
    ("total", po::value<std::string>(&total)->implicit_value("true")->default_value("false"),
     "Add up the interfaces the filter keeps: 'true' reports them and one more record named 'total', 'only' reports the total alone. "
     "Rates and counters are sums; the total has no link speed, so its usage_* are 0. "
     "A total of no interfaces is not reported: the check then answers with its empty state. "
     "With mode=both the total counts an interface once, whichever of its two records the filter keeps. With mode=adapter or mode=both a NIC "
     "team and its members are all counted unless the filter leaves one of them out, e.g. filter=team = ''.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  modern_filter::total_row::mode total_mode;
  if (!modern_filter::total_row::parse_mode(total, total_mode)) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid total '" + total + "': expected true, false or only");
  }

  if (mode != "interface" && mode != "adapter" && mode != "both") {
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid mode '" + mode + "': expected interface, adapter, or both");
  }

  if (!filter_helper.build_filter(filter)) return;
  modern_filter::total_row::selector<filter_type> totals(total_mode, data.filter_string, "is_total = 1");
  std::string total_error;
  if (!totals.build(filter, data.debug, total_error)) return nscapi::protobuf::functions::set_response_bad(*response, total_error);
  network_interface sum = make_total();
  std::set<std::string> counted;
  for (const nics_type::value_type v : nicdata) {
    if (mode != "both" && v.get_source() != mode) continue;
    const std::shared_ptr<filter_obj> record(new filter_obj(v));
    // mode=both lists an interface under both sources, by the same name:
    // count it once, from whichever of its records the filter keeps. A record
    // only one source has (a NIC team in "adapter") is counted as it is with
    // that source alone.
    if (totals.adds_up() && counted.count(v.get_name()) == 0 && totals.selects(filter, record)) {
      counted.insert(v.get_name());
      sum.add(v);
    }
    if (totals.reports_records()) filter.match(record);
  }
  if (totals.has_total()) filter.match(std::make_shared<filter_obj>(sum));
  filter_helper.post_process(filter);
}
}  // namespace check

}  // namespace network_check