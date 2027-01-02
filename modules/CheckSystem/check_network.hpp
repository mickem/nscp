// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/shared_mutex.hpp>
#include <boost/unordered_map.hpp>
#include <cmath>
#include <list>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <string>
#include <threads/stop_signal.hpp>
#include <vector>
#include <win/wmi/wmi_query.hpp>

namespace network_check {
struct helper {
  static std::string parse_nif_name(std::string name);
  static std::string parse_prd_name(std::string name);

  static std::string nif_query;
  static std::string prd_query;
  // Win32_PerfRawData_Tcpip_NetworkAdapter is a superset of NetworkInterface that
  // also exposes counters for NIC team aggregates (issue #625). It uses the
  // friendlier Windows adapter name rather than the MIB-style name used by
  // NetworkInterface, so the two name spaces partially overlap but are not
  // identical — we fetch both and let the caller pick via mode=.
  static std::string prd_adapter_query;
};

// The counters of one adapter as Win32_PerfRawData_Tcpip_Network* gives them:
// totals since boot, despite the "Persec" the byte and packet properties are
// named with.
struct network_counters {
  long long bytes_received = 0;
  long long bytes_sent = 0;
  long long bytes_total = 0;
  long long packets_received = 0;
  long long packets_sent = 0;
  long long errors_received = 0;
  long long errors_sent = 0;
  long long discards_received = 0;
  long long discards_sent = 0;
};

// A rate to three decimals: enough for one event in some minutes, without the
// digits a division leaves.
inline double rounded_rate(const double rate) { return std::round(rate * 1000.0) / 1000.0; }

// Two counters added up into one that starts over as they do. Each of two
// 32-bit counters starts over on its own, which would take 4294967296 off a
// plain sum and leave a large number behind: neither more traffic nor a
// restart. Kept in 32 bits the sum does not notice it, and starts over itself.
long long add_counters(long long first, long long second, bool is_32_bit);

struct network_interface {
  std::string name;
  std::string NetConnectionID;
  std::string MACAddress;
  std::string NetConnectionStatus;
  std::string NetEnabled;
  // Display copy of the Win32_NetworkAdapter Speed property (e.g.
  // "1000000000" or "Unknown"). Use SpeedBps below for arithmetic.
  std::string Speed;
  // Negotiated link speed in bits per second, parsed from `Speed`.
  // **Best-effort**: WMI's Speed property is the negotiated link speed,
  // which is not always what you'd call "usable throughput". Documented
  // unreliable cases:
  //   - Virtual adapters (VPN tunnels, loopback, some Hyper-V vNICs)
  //     report "Unknown" / empty -> we store 0.
  //   - NIC team aggregates may report 0 or ~0ULL on some Windows builds.
  //   - Wireless drivers may report a fixed nominal rate (e.g. 54000000
  //     for legacy 802.11g) regardless of the live MCS rate.
  //   - For NIC teams in mode=adapter, the value may be the sum of the
  //     member links OR the per-link speed depending on the driver.
  // Anything derived from SpeedBps (usage_in / usage_out / usage_total)
  // inherits the same best-effort caveats - see the getUsage*Pct
  // methods. Filter on `speed_bps > 0` to gate on "we know the link speed
  // well enough to compute a percentage".
  long long SpeedBps;
  // Which WMI class this entry was collected from: "interface" (the legacy
  // Win32_PerfRawData_Tcpip_NetworkInterface) or "adapter"
  // (Win32_PerfRawData_Tcpip_NetworkAdapter, which also reports team aggregates).
  std::string source;
  // NIC-team membership (MSFT_NetLbfoTeamMember in ROOT\StandardCimv2). Empty
  // when this adapter is not a team member or when the LBFO WMI provider is
  // unavailable (client SKUs, older Windows). team_status is the raw
  // MSFT_NetLbfoTeamMember.OperationalStatus value rendered as a string.
  std::string team;
  std::string team_status;
  // The record `total=true` adds: the sum of the interfaces the filter keeps,
  // not an interface. See add() and make_total().
  bool is_total = false;
  bool has_nif;
  bool has_prd;
  // The last reading of the counters: what the *_total, rx_* and tx_*
  // keywords show, and what the next sample's rates are taken from. has_totals
  // says whether there is one.
  network_counters totals;
  bool has_totals = false;
  // The rates as measured. The accessors round them for the report - packets to
  // three decimals, the others to a whole number - so that a sum is rounded
  // once, and not added up from rounded parts.
  double BytesReceivedPersec;
  double BytesSentPersec;
  double BytesTotalPersec;
  // Packet / error / discard rates, per second like the byte rates above (the
  // counters themselves are in `totals`). A healthy NIC reads ~0 errors and
  // discards per second and any sustained rate is an alertable signal.
  double PacketsReceivedPersec;
  double PacketsSentPersec;
  double PacketsReceivedErrors;
  double PacketsOutboundErrors;
  double PacketsReceivedDiscarded;
  double PacketsOutboundDiscarded;

  network_interface()
      : SpeedBps(0),
        source("interface"),
        has_nif(false),
        has_prd(false),
        BytesReceivedPersec(0),
        BytesSentPersec(0),
        BytesTotalPersec(0),
        PacketsReceivedPersec(0),
        PacketsSentPersec(0),
        PacketsReceivedErrors(0),
        PacketsOutboundErrors(0),
        PacketsReceivedDiscarded(0),
        PacketsOutboundDiscarded(0) {}
  // Defaulted copy/assignment: memberwise copy is exactly what the previous
  // hand-written copy ctor did, and defaulting means new fields can't be
  // forgotten in the copy (the old explicit list was a maintenance hazard).
  network_interface(const network_interface &other) = default;
  network_interface &operator=(const network_interface &other) = default;

  std::string show() const { return name + " (" + NetConnectionID + ")"; }

  void read_wna(wmi_impl::row r);
  void read_prd(wmi_impl::row r, long long delta);
  // Take in a new reading of the counters, `seconds` after the last one: the
  // rates since then, and the reading as the new totals. The first reading has
  // nothing to take a rate over, and neither has one in the same second or a
  // counter that went backwards (the adapter was reset): those rates are 0.
  void update_counters(const network_counters &now, long long seconds);

  // Team aggregates show up in NetworkAdapter perfraw but have no matching
  // Win32_NetworkAdapter row, so has_nif is false for them. Accept either
  // metadata or counters as "complete enough to report".
  bool is_compleate() const { return has_nif || has_prd; }
  void build_metrics(PB::Metrics::MetricsBundle *section) const;
  // The nine per-second rates alone, labelled with `name`: what build_metrics
  // publishes after the adapter's strings, and all a total has to publish -
  // not its counters, as a sum falls when one of its adapters goes away and a
  // reader takes that for a restart.
  void build_rate_metrics(PB::Metrics::MetricsBundle *section) const;

  std::string get_name() const { return name; }
  std::string get_NetConnectionID() const { return NetConnectionID; }
  std::string get_MACAddress() const { return MACAddress; }
  std::string get_NetConnectionStatus() const { return NetConnectionStatus; }
  std::string get_NetEnabled() const { return NetEnabled; }
  std::string get_Speed() const { return Speed; }
  std::string get_source() const { return source; }
  std::string get_team() const { return team; }
  std::string get_team_status() const { return team_status; }

  long long getBytesReceivedPersec() const { return std::llround(BytesReceivedPersec); }
  long long getBytesSentPersec() const { return std::llround(BytesSentPersec); }
  long long getBytesTotalPersec() const { return std::llround(BytesTotalPersec); }

  double getPacketsReceivedPersec() const { return rounded_rate(PacketsReceivedPersec); }
  double getPacketsSentPersec() const { return rounded_rate(PacketsSentPersec); }
  long long getPacketsReceivedErrors() const { return std::llround(PacketsReceivedErrors); }
  long long getPacketsOutboundErrors() const { return std::llround(PacketsOutboundErrors); }
  long long getPacketsReceivedDiscarded() const { return std::llround(PacketsReceivedDiscarded); }
  long long getPacketsOutboundDiscarded() const { return std::llround(PacketsOutboundDiscarded); }
  long long getReceivedTotal() const { return totals.bytes_received; }
  long long getSentTotal() const { return totals.bytes_sent; }
  long long getReceivedPacketsTotal() const { return totals.packets_received; }
  long long getSentPacketsTotal() const { return totals.packets_sent; }
  long long getRxErrors() const { return totals.errors_received; }
  long long getTxErrors() const { return totals.errors_sent; }
  long long getRxDropped() const { return totals.discards_received; }
  long long getTxDropped() const { return totals.discards_sent; }
  long long get_is_total() const { return is_total ? 1 : 0; }

  // Add another interface's traffic to this one (a total). The rates add
  // up, and so do the counters. A sum has no adapter behind it: no
  // connection id, MAC, status or link speed, so its usage_* read 0, as for
  // any interface of unknown speed.
  void add(const network_interface &other) {
    BytesReceivedPersec += other.BytesReceivedPersec;
    BytesSentPersec += other.BytesSentPersec;
    BytesTotalPersec += other.BytesTotalPersec;
    PacketsReceivedPersec += other.PacketsReceivedPersec;
    PacketsSentPersec += other.PacketsSentPersec;
    PacketsReceivedErrors += other.PacketsReceivedErrors;
    PacketsOutboundErrors += other.PacketsOutboundErrors;
    PacketsReceivedDiscarded += other.PacketsReceivedDiscarded;
    PacketsOutboundDiscarded += other.PacketsOutboundDiscarded;
    totals.bytes_received += other.totals.bytes_received;
    totals.bytes_sent += other.totals.bytes_sent;
    totals.bytes_total += other.totals.bytes_total;
    totals.packets_received += other.totals.packets_received;
    totals.packets_sent += other.totals.packets_sent;
    totals.errors_received += other.totals.errors_received;
    totals.errors_sent += other.totals.errors_sent;
    totals.discards_received += other.totals.discards_received;
    totals.discards_sent += other.totals.discards_sent;
  }

  // Best-effort: parsed negotiated link speed in bits/sec. Returns 0 when
  // WMI reported the Speed as Unknown/empty/zero. See the SpeedBps field
  // comment above for the full caveat list.
  long long getSpeedBps() const { return SpeedBps; }

  // Best-effort percent usage of the link, derived from SpeedBps. Reads
  // as 0 when the speed is unknown (so dashboards and `<`-style alert
  // rules behave naturally - no negative sentinel to special-case). The
  // unfortunate consequence is that "speed unknown" looks identical to
  // "0% busy"; callers that need to distinguish them must inspect
  // `speed_bps` directly. Inherits all the reliability caveats of
  // SpeedBps - for hard thresholds, filter on `speed_bps > 0` first or
  // stick to absolute byte-rate thresholds.
  long long getUsageInPct() const;
  long long getUsageOutPct() const;
  long long getUsageTotalPct() const;
};

typedef std::list<network_interface> nics_type;

// An empty total: named "total", with "total" as its source.
inline network_interface make_total() {
  network_interface total;
  total.name = "total";
  total.source = "total";
  total.is_total = true;
  return total;
}
typedef boost::unordered_map<std::string, network_interface> netmap_type;

// The adapters the network metrics section publishes, one per name, in the
// order the collector listed them. The collector reports one entry per
// (adapter, WMI source); the first entry of a name wins, unless it has no
// counters and a later one does.
std::vector<const network_interface *> metrics_adapters(const nics_type &data);

// Whether an adapter is a loopback, by its WMI name ("Software Loopback
// Interface 1", "Microsoft KM-TEST Loopback Adapter"), case-insensitively.
bool is_loopback_adapter(const std::string &name);

// The `total` instance of the network metrics section: the traffic entering
// and leaving the host, counted once. That is the sum of the adapters in
// `adapters` (metrics_adapters()'s list, one entry per name) that
// Win32_NetworkAdapter lists as physical and that have counters, except a
// loopback and except a NIC team's own adapter, whose members are counted
// instead. A row the perf class reported under a name of its own - the team
// aggregate, or another spelling of a listed adapter - is not added. Returns false, leaving `total` alone,
// when no adapter is left to add up or when an adapter is itself named
// `total`, whose keys the sum would collide with.
bool metrics_total(const std::vector<const network_interface *> &adapters, network_interface &total);

class network_data {
  boost::shared_mutex mutex_;
  bool fetch_network_;
  nics_type nics_;
  boost::posix_time::ptime last_;

 public:
  network_data() : fetch_network_(true), last_(boost::posix_time::second_clock::local_time()) {}

  // `stop` is the collector's stop signal: when it fires mid-query the WMI
  // operation is abandoned, nothing is published and wmi_impl::wmi_aborted
  // propagates to the caller. Null runs the classic blocking queries.
  void fetch(const threads::stop_signal *stop = nullptr);
  nics_type get();

 private:
  void query_nif(netmap_type &netmap, HANDLE abort_event);
  void query_prd(netmap_type &netmap, long long delta, const std::string &query, bool allow_insert, HANDLE abort_event);
  // Best-effort: annotate entries in both maps with NIC-team membership. Never
  // throws — the LBFO provider is absent on many systems and that is not an error.
  void query_team(netmap_type &if_netmap, netmap_type &ad_netmap, HANDLE abort_event);
  bool fetch_team_ = true;
  // Win32_PerfRawData_Tcpip_NetworkAdapter only exists on Windows 8 / Server
  // 2012 and later; cleared the first time the class turns out to be missing.
  bool fetch_adapter_ = true;
};

namespace check {
void check_network(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, nics_type data);

}

}  // namespace network_check
