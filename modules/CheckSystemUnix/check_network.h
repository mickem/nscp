// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#ifndef NSCP_CHECK_NETWORK_H
#define NSCP_CHECK_NETWORK_H

#include <cmath>
#include <list>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <parsers/where/node.hpp>
#include <string>

class pdh_thread;

namespace network_check {

// A rate to three decimals: enough for one event in some minutes, without the
// digits a division leaves.
inline double rounded_rate(const double rate) { return std::round(rate * 1000.0) / 1000.0; }

// One network interface, mirroring the field set exposed by the Windows
// check_network so queries are portable. Byte/packet rates are per-second values
// computed by the collector from the cumulative /proc/net/dev counters; metadata
// (status/MAC/speed) comes from /sys/class/net/<iface>/.
struct network_interface {
  std::string name;
  std::string status;  // operstate: "up", "down", "unknown"
  std::string mac;     // hardware address
  // Negotiated link speed in bits/sec, parsed from /sys/class/net/<iface>/speed
  // (MBit/s). 0 when unknown (virtual interfaces, link down). Filter on
  // speed_bps > 0 before relying on the usage_* percentages.
  long long speed_bps;

  // The rates as measured. The accessors round them for the report - bytes to a
  // whole number, packets to three decimals - so that a sum is rounded
  // once, and not added up from rounded parts.
  double rx_bytes_per_sec;
  double tx_bytes_per_sec;
  double rx_packets_per_sec;
  double tx_packets_per_sec;
  // Cumulative error counters (since boot), as reported by /proc/net/dev.
  long long rx_errors;
  long long tx_errors;
  // The other counters as the kernel keeps them: totals since the interface
  // came up, which for a NIC is since boot.
  long long rx_dropped = 0;
  long long tx_dropped = 0;
  long long rx_bytes_total = 0;
  long long tx_bytes_total = 0;
  long long rx_packets_total = 0;
  long long tx_packets_total = 0;
  // What the error and drop counters grew by, per second.
  double rx_errors_per_sec = 0;
  double tx_errors_per_sec = 0;
  double rx_dropped_per_sec = 0;
  double tx_dropped_per_sec = 0;
  // The record `total=true` adds: the sum of the interfaces the filter keeps,
  // not an interface. See total_of().
  bool is_total = false;
  // Backed by a device of its own rather than stacked on other interfaces;
  // see collector_source::net_sample. Decides what the metrics total sums.
  bool physical = false;

  network_interface()
      : speed_bps(0),
        rx_bytes_per_sec(0),
        tx_bytes_per_sec(0),
        rx_packets_per_sec(0),
        tx_packets_per_sec(0),
        rx_errors(0),
        tx_errors(0) {}
  network_interface(const network_interface &other) = default;
  network_interface &operator=(const network_interface &other) = default;

  std::string get_name() const { return name; }
  std::string get_status() const { return status; }
  std::string get_enabled() const { return status == "up" ? "true" : "false"; }
  std::string get_mac() const { return mac; }
  long long get_speed_bps() const { return speed_bps; }

  long long get_received() const { return std::llround(rx_bytes_per_sec); }
  long long get_sent() const { return std::llround(tx_bytes_per_sec); }
  long long get_total() const { return std::llround(rx_bytes_per_sec + tx_bytes_per_sec); }
  double get_received_packets() const { return rounded_rate(rx_packets_per_sec); }
  double get_sent_packets() const { return rounded_rate(tx_packets_per_sec); }
  long long get_rx_errors() const { return rx_errors; }
  long long get_tx_errors() const { return tx_errors; }
  long long get_rx_dropped() const { return rx_dropped; }
  long long get_tx_dropped() const { return tx_dropped; }
  long long get_received_total() const { return rx_bytes_total; }
  long long get_sent_total() const { return tx_bytes_total; }
  long long get_received_packets_total() const { return rx_packets_total; }
  long long get_sent_packets_total() const { return tx_packets_total; }
  long long get_errors_in() const { return std::llround(rx_errors_per_sec); }
  long long get_errors_out() const { return std::llround(tx_errors_per_sec); }
  long long get_discards_in() const { return std::llround(rx_dropped_per_sec); }
  long long get_discards_out() const { return std::llround(tx_dropped_per_sec); }
  long long get_is_total() const { return is_total ? 1 : 0; }

  // Add another interface's traffic to this one (a total). The link is up
  // when any of them is, down when all of them are and unknown otherwise; a
  // sum has no MAC and no link speed, so the usage_*
  // percentages of a total read 0, as for any interface of unknown speed.
  void add(const network_interface &other) {
    rx_bytes_per_sec += other.rx_bytes_per_sec;
    tx_bytes_per_sec += other.tx_bytes_per_sec;
    rx_packets_per_sec += other.rx_packets_per_sec;
    tx_packets_per_sec += other.tx_packets_per_sec;
    rx_errors += other.rx_errors;
    tx_errors += other.tx_errors;
    rx_dropped += other.rx_dropped;
    tx_dropped += other.tx_dropped;
    rx_bytes_total += other.rx_bytes_total;
    tx_bytes_total += other.tx_bytes_total;
    rx_packets_total += other.rx_packets_total;
    tx_packets_total += other.tx_packets_total;
    rx_errors_per_sec += other.rx_errors_per_sec;
    tx_errors_per_sec += other.tx_errors_per_sec;
    rx_dropped_per_sec += other.rx_dropped_per_sec;
    tx_dropped_per_sec += other.tx_dropped_per_sec;
    if (other.status == "up") {
      status = "up";
    } else if (status != "up" && other.status != "down") {
      // The loopback and most virtual links do not say: not a link that is down.
      status = "unknown";
    }
  }

  // Best-effort percent-of-link-speed. Reads as 0 when the link speed is
  // unknown so dashboards / `<`-style alerts behave naturally; filter on
  // speed_bps > 0 to distinguish "idle" from "speed unknown".
  long long get_usage_in() const { return speed_bps <= 0 ? 0 : (get_received() * 8 * 100) / speed_bps; }
  long long get_usage_out() const { return speed_bps <= 0 ? 0 : (get_sent() * 8 * 100) / speed_bps; }
  long long get_usage_total() const { return speed_bps <= 0 ? 0 : (get_total() * 8 * 100) / speed_bps; }

  std::string get_received_human(parsers::where::evaluation_context context) const;
  std::string get_sent_human(parsers::where::evaluation_context context) const;
  std::string get_total_human(parsers::where::evaluation_context context) const;

  std::string show() const { return name; }
};

typedef std::list<network_interface> nics_type;

// An empty total: named "total", link down until an interface that is up is
// added to it.
inline network_interface make_total() {
  network_interface total;
  total.name = "total";
  total.status = "down";
  total.is_total = true;
  return total;
}

void check_network(std::shared_ptr<pdh_thread> collector, const PB::Commands::QueryRequestMessage::Request &request,
                   PB::Commands::QueryResponseMessage::Response *response);

// Whether an interface is the loopback, by name: `lo` on Linux, `lo0` (or
// another `lo<N>`) on macOS. The collector keeps no interface type, and the
// name is what both kernels have always called it.
bool is_loopback_name(const std::string &name);

// The `total` instance of the network metrics section: the traffic entering
// and leaving the host, counted once. That is the sum of the `physical`
// interfaces - a bond, bridge, VLAN, veth pair or tunnel carries bytes one of
// those has already counted (or, between two containers, bytes that never
// leave the host), so adding them would count the same traffic once per
// layer. A host with no physical interface at all - a container, whose eth0
// is one end of a veth pair - falls back to every interface except the
// loopback, which is right for the usual single interface and may count
// stacked ones twice. Returns false, leaving `total` alone, when there is
// nothing to add up or when an interface is itself named `total`, whose keys
// the sum would collide with.
bool metrics_total(const nics_type &data, network_interface &total);

// The network section of the metrics snapshot: one instance per interface and
// the `total` from metrics_total(), which is published at every level that
// publishes the section (a summary keeps only it).
void build_network_metrics(PB::Metrics::MetricsBundle *parent, const nics_type &data);

}  // namespace network_check

#endif  // NSCP_CHECK_NETWORK_H
