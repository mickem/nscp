// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

namespace check_rds {
namespace check_rds_internal {

// One Win32_TSLicenseKeyPack row, decoupled from WMI so the check logic and
// rendering can be unit tested without a licensing server.
struct license_key_pack {
  long long id = 0;
  std::string description;      // TypeAndModel, e.g. "RDS Per User CAL"
  std::string product_version;  // e.g. "Windows Server 2022"
  long long keypack_type = 0;   // Raw KeyPackType value
  long long total = 0;
  long long issued = 0;
  long long available = 0;
};

// Human-readable name for a Win32_TSLicenseKeyPack.KeyPackType value.
inline std::string keypack_type_name(const long long type) {
  switch (type) {
    case 0:
      return "unknown";
    case 1:
      return "retail";
    case 2:
      return "volume";
    case 3:
      return "concurrent";
    case 4:
      return "temporary";
    case 5:
      return "open";
    case 6:
      return "built-in";
    default:
      return "type_" + std::to_string(type);
  }
}

// True when a "Terminal Services Session" counter instance is an actual
// session (console or RDP); the "Services" instance is the aggregate for
// session 0 / system processes, not a user session.
inline bool is_session_instance(const std::string &instance) { return instance != "Services"; }

// One remote session's transport and graphics quality, decoupled from PDH so
// the merge of the two counter sets can be unit tested without a session host.
struct experience_record {
  std::string session;
  // "RemoteFX Network" (the set kept its name when the RemoteFX vGPU was
  // removed; it is the RDP transport's counter set on current Windows).
  bool has_network = false;
  double tcp_rtt = 0.0;  // ms
  double udp_rtt = 0.0;
  double base_tcp_rtt = 0.0;
  double base_udp_rtt = 0.0;
  double tcp_bandwidth = 0.0;  // kbit/s
  double udp_bandwidth = 0.0;
  double loss_rate = 0.0;  // %
  double retransmission_rate = 0.0;
  double fec_rate = 0.0;
  long long sent_bytes = 0;
  long long received_bytes = 0;
  // "RemoteFX Graphics"
  bool has_graphics = false;
  double encoding_time = 0.0;          // ms
  double frame_quality = 0.0;          // % of source fidelity
  double frames_skipped_client = 0.0;  // frames/s
  double frames_skipped_network = 0.0;
  double frames_skipped_server = 0.0;
  double input_fps = 0.0;
  double output_fps = 0.0;
  double source_fps = 0.0;
  double compression_ratio = 0.0;

  // RDP keeps its TCP connection open when it moves the session onto UDP, so
  // both sets of counters can carry values at once and neither "the higher"
  // nor "the lower" names the transport in use. A session that has UDP
  // figures is on UDP - that is the path RDP prefers and the one carrying the
  // graphics - and one without them fell back to TCP. The three combined
  // values always come from that one transport, never a mix.
  // Only the current figures decide: the base RTT is the best round trip
  // ever seen and may outlive a UDP path the session has since fallen off.
  bool on_udp() const { return udp_rtt > 0 || udp_bandwidth > 0; }
  std::string transport() const { return !has_network ? "" : on_udp() ? "udp" : "tcp"; }
  double rtt() const { return on_udp() ? udp_rtt : tcp_rtt; }
  double base_rtt() const { return on_udp() ? base_udp_rtt : base_tcp_rtt; }
  double bandwidth() const { return on_udp() ? udp_bandwidth : tcp_bandwidth; }
  double frames_skipped() const { return frames_skipped_client + frames_skipped_network + frames_skipped_server; }

  std::string show() const { return session + " (rtt " + std::to_string(rtt()) + "ms)"; }
};

typedef std::map<std::string, std::map<std::string, double> > instance_values;

inline double counter_value(const std::map<std::string, double> &values, const std::string &counter) {
  const auto it = values.find(counter);
  return it == values.end() ? 0.0 : it->second;
}

// Orders instance names without regard to ASCII case. Windows does not spell a
// session the same way in the two sets: "RemoteFX Network" has "RDP-tcp 0"
// where "RemoteFX Graphics" has "RDP-Tcp 0" (Windows Server 2025).
struct session_name_less {
  bool operator()(const std::string &a, const std::string &b) const {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](const unsigned char x, const unsigned char y) {
      return std::tolower(x) < std::tolower(y);
    });
  }
};

// Join the per-session instances of the network and the graphics counter
// sets into one record per session. A session only one of the sets knows
// (the graphics set has no instance until the session has drawn something,
// and is absent on some SKUs) still gets a record, flagged through
// has_network / has_graphics so a threshold can tell "0" from "not measured".
// The join ignores case, see session_name_less; the record is named as the
// network set spells the session, and as the graphics set does only for a
// session the network set does not have, so the name (and with it the
// perfdata label) does not change when the graphics instance appears.
inline std::vector<experience_record> merge_experience(const instance_values &network, const instance_values &graphics) {
  std::map<std::string, experience_record, session_name_less> merged;
  for (const auto &entry : network) {
    experience_record &r = merged[entry.first];
    const auto &v = entry.second;
    r.has_network = true;
    r.tcp_rtt = counter_value(v, "Current TCP RTT");
    r.udp_rtt = counter_value(v, "Current UDP RTT");
    r.base_tcp_rtt = counter_value(v, "Base TCP RTT");
    r.base_udp_rtt = counter_value(v, "Base UDP RTT");
    r.tcp_bandwidth = counter_value(v, "Current TCP Bandwidth");
    r.udp_bandwidth = counter_value(v, "Current UDP Bandwidth");
    r.loss_rate = counter_value(v, "Loss rate");
    r.retransmission_rate = counter_value(v, "Retransmission rate");
    r.fec_rate = counter_value(v, "FEC rate");
    r.sent_bytes = static_cast<long long>(counter_value(v, "Total Sent Bytes"));
    r.received_bytes = static_cast<long long>(counter_value(v, "Total Received Bytes"));
  }
  for (const auto &entry : graphics) {
    experience_record &r = merged[entry.first];
    const auto &v = entry.second;
    r.has_graphics = true;
    r.encoding_time = counter_value(v, "Average Encoding Time");
    r.frame_quality = counter_value(v, "Frame Quality");
    r.frames_skipped_client = counter_value(v, "Frames Skipped/Second - Insufficient Client Resources");
    r.frames_skipped_network = counter_value(v, "Frames Skipped/Second - Insufficient Network Resources");
    r.frames_skipped_server = counter_value(v, "Frames Skipped/Second - Insufficient Server Resources");
    r.input_fps = counter_value(v, "Input Frames/Second");
    r.output_fps = counter_value(v, "Output Frames/Second");
    r.source_fps = counter_value(v, "Source Frames/Second");
    r.compression_ratio = counter_value(v, "Graphics Compression ratio");
  }
  std::vector<experience_record> out;
  out.reserve(merged.size());
  for (auto &entry : merged) {
    entry.second.session = entry.first;
    out.push_back(entry.second);
  }
  return out;
}

}  // namespace check_rds_internal
}  // namespace check_rds
