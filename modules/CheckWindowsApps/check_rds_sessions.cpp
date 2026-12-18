// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_rds_sessions.hpp"

#include <boost/algorithm/string/trim.hpp>
#include <boost/program_options.hpp>
#include <map>
#include <memory>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>
#include <vector>
#include <win/pdh/pdh_enumerations.hpp>
#include <win/pdh/pdh_interface.hpp>
#include <win/pdh/pdh_object_gather.hpp>

#include "check_rds_internal.hpp"

namespace po = boost::program_options;

namespace check_rds {

using check_rds_internal::is_session_instance;

namespace {

std::string counters_error(const std::string &object, const PDH::pdh_exception &e) {
  // PDH messages come from FormatMessage and end in \r\n; trim so the check
  // output stays a single line.
  std::string reason = e.reason();
  boost::algorithm::trim(reason);
  return "Remote Desktop Services counters (" + object + ") not available - is the role installed on this host? (" + reason + ")";
}

using PDH::value_of;

}  // namespace

// ---------------------------------------------------------------------------
// check_rds_sessions — session counts on a session host
// ---------------------------------------------------------------------------

namespace rds_sessions_filter {

struct filter_obj {
  long long active = 0;
  long long inactive = 0;
  long long total = 0;

  std::string show() const { return std::to_string(active) + " active, " + std::to_string(inactive) + " inactive"; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler() {
    registry_.add_int_var("active", parsers::where::type_int, [](auto obj) { return obj->active; }, "Sessions with a connected user")
        .add_int_perf("", "", "_active");
    registry_.add_int_var("inactive", parsers::where::type_int, [](auto obj) { return obj->inactive; }, "Disconnected (idle) sessions still holding resources")
        .add_int_perf("", "", "_inactive");
    registry_.add_int_var("total_sessions", parsers::where::type_int, [](auto obj) { return obj->total; }, "Total sessions on the host")
        .add_int_perf("", "", "_total");
  }
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

}  // namespace rds_sessions_filter

void check_rds_sessions(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  using rds_sessions_filter::filter;
  using rds_sessions_filter::filter_obj;

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);

  filter f;
  filter_helper.add_options("", "", "", f.get_filter_syntax(), "unknown");
  filter_helper.add_short_threshold("total_sessions", modern_filter::shorthand::above);
  filter_helper.add_syntax("${status}: ${list}", "${active} active, ${inactive} inactive (${total_sessions} total)", "sessions", "No session counters found", "");
  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(f)) return;
  f.add_manual_perf("active");
  f.add_manual_perf("inactive");
  f.add_manual_perf("total_sessions");

  std::map<std::string, double> values;
  try {
    values = PDH::gather_object_values("Terminal Services", {"Active Sessions", "Inactive Sessions", "Total Sessions"}, false);
  } catch (const PDH::pdh_exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, counters_error("Terminal Services", e));
  }

  auto obj = std::make_shared<filter_obj>();
  obj->active = static_cast<long long>(value_of(values, "Active Sessions"));
  obj->inactive = static_cast<long long>(value_of(values, "Inactive Sessions"));
  obj->total = static_cast<long long>(value_of(values, "Total Sessions"));
  f.match(obj);

  filter_helper.post_process(f);
}

// ---------------------------------------------------------------------------
// check_rds_session_load — per-session resource usage
// ---------------------------------------------------------------------------

namespace rds_session_load_filter {

struct filter_obj {
  std::string session;
  double cpu = 0.0;
  long long working_set = 0;
  long long total_bytes = 0;

  std::string show() const { return session + " (ws " + std::to_string(working_set) + "B)"; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler() {
    registry_.add_string_var("session", [](auto obj) { return obj->session; }, "Counter instance name (Console, Services, RDP-Tcp <n>, ...)");
    registry_.add_float("cpu", [](auto obj) { return obj->cpu; }, "% processor time of the session (needs averages=true, otherwise 0)")
        .add_float_perf("%", "", "_cpu");
    registry_.add_int_var("working_set", parsers::where::type_int, [](auto obj) { return obj->working_set; }, "Working set of the session in bytes")
        .add_int_perf("B", "", "_working_set");
    registry_.add_int_var("total_bytes", parsers::where::type_int, [](auto obj) { return obj->total_bytes; },
                          "Protocol bytes in+out since the session connected")
        .add_int_perf("B", "", "_total_bytes");
  }
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

}  // namespace rds_session_load_filter

void check_rds_session_load(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  using rds_session_load_filter::filter;
  using rds_session_load_filter::filter_obj;

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);
  bool averages = false;
  bool sessions_only = false;

  filter f;
  filter_helper.add_options("", "", "", f.get_filter_syntax(), "ok");
  filter_helper.add_syntax("${status}: ${list}", "${session}: ${cpu}% cpu, ${working_set}B working set", "${session}", "No sessions found", "");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("averages", po::value<bool>(&averages)->implicit_value(true)->default_value(false),
        "Collect a second sample after one second so the cpu keyword carries a real value.")
    ("sessions-only", po::value<bool>(&sessions_only)->implicit_value(true)->default_value(false),
        "Skip the 'Services' aggregate instance (session 0 / system processes) and report only console/RDP sessions.")
    ;
  // clang-format on
  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(f)) return;
  f.add_manual_perf("working_set");

  PDH::object_instance_values sessions;
  try {
    sessions = PDH::gather_object_instances("Terminal Services Session", {"% Processor Time", "Working Set", "Total Bytes"}, averages);
  } catch (const PDH::pdh_exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, counters_error("Terminal Services Session", e));
  }

  for (const auto &entry : sessions) {
    if (sessions_only && !is_session_instance(entry.first)) continue;
    auto obj = std::make_shared<filter_obj>();
    obj->session = entry.first;
    obj->cpu = value_of(entry.second, "% Processor Time");
    obj->working_set = static_cast<long long>(value_of(entry.second, "Working Set"));
    obj->total_bytes = static_cast<long long>(value_of(entry.second, "Total Bytes"));
    f.match(obj);
  }

  filter_helper.post_process(f);
}

// ---------------------------------------------------------------------------
// check_rds_experience — per-session RDP transport and graphics quality
// ---------------------------------------------------------------------------

namespace rds_experience_filter {

typedef check_rds_internal::experience_record filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler() {
    using parsers::where::type_bool;
    using parsers::where::type_int;
    registry_.add_string_var("session", [](auto obj) { return obj->session; }, "Counter instance name of the remote session (RDP-Tcp <n>)");
    registry_.add_string_var(
        "transport", [](auto obj) { return obj->transport(); },
        "Transport that rtt, base_rtt and bandwidth are read from: udp when the session has UDP figures, otherwise tcp");
    registry_
        .add_float(
            "rtt", [](auto obj) { return obj->rtt(); },
            "Current round-trip time in milliseconds on the transport the session uses (udp_rtt or tcp_rtt, see transport; 0 when has_network is false)")
        .add_float_perf("ms", "", "_rtt");
    registry_.add_float("tcp_rtt", [](auto obj) { return obj->tcp_rtt; }, "Current TCP round-trip time in milliseconds").add_float_perf("ms", "", "_tcp_rtt");
    registry_.add_float("udp_rtt", [](auto obj) { return obj->udp_rtt; }, "Current UDP round-trip time in milliseconds").add_float_perf("ms", "", "_udp_rtt");
    registry_
        .add_float(
            "base_rtt", [](auto obj) { return obj->base_rtt(); },
            "Base (best observed) round-trip time in milliseconds (base_udp_rtt or base_tcp_rtt, see transport)")
        .add_float_perf("ms", "", "_base_rtt");
    registry_.add_float(
                 "base_tcp_rtt", [](auto obj) { return obj->base_tcp_rtt; }, "Base TCP round-trip time in milliseconds")
        .add_float_perf("ms", "", "_base_tcp_rtt");
    registry_.add_float(
                 "base_udp_rtt", [](auto obj) { return obj->base_udp_rtt; }, "Base UDP round-trip time in milliseconds")
        .add_float_perf("ms", "", "_base_udp_rtt");
    registry_
        .add_float(
            "bandwidth", [](auto obj) { return obj->bandwidth(); },
            "Bandwidth the transport currently detects, in kbit/s (udp_bandwidth or tcp_bandwidth, see transport; 0 when has_network is false)")
        .add_float_perf("", "", "_bandwidth");
    registry_.add_float(
                 "tcp_bandwidth", [](auto obj) { return obj->tcp_bandwidth; }, "Bandwidth detected on the TCP transport, in kbit/s")
        .add_float_perf("", "", "_tcp_bandwidth");
    registry_.add_float(
                 "udp_bandwidth", [](auto obj) { return obj->udp_bandwidth; }, "Bandwidth detected on the UDP transport, in kbit/s")
        .add_float_perf("", "", "_udp_bandwidth");
    registry_.add_float("loss_rate", [](auto obj) { return obj->loss_rate; }, "Packet loss rate in percent").add_float_perf("%", "", "_loss_rate");
    registry_.add_float(
                 "retransmission_rate", [](auto obj) { return obj->retransmission_rate; }, "Packet retransmission rate in percent")
        .add_float_perf("%", "", "_retransmission_rate");
    registry_.add_float("fec_rate", [](auto obj) { return obj->fec_rate; }, "Forward error correction rate in percent").add_float_perf("%", "", "_fec_rate");
    registry_.add_int_var(
                 "sent_bytes", type_int, [](auto obj) { return obj->sent_bytes; }, "Bytes sent to the client since the session connected")
        .add_int_perf("B", "", "_sent_bytes");
    registry_
        .add_int_var(
            "received_bytes", type_int, [](auto obj) { return obj->received_bytes; }, "Bytes received from the client since the session connected")
        .add_int_perf("B", "", "_received_bytes");
    registry_
        .add_float(
            "frame_quality", [](auto obj) { return obj->frame_quality; },
            "Quality of the output frames as a percentage of the source frame quality (0 when has_graphics is false)")
        .add_float_perf("%", "", "_frame_quality");
    registry_.add_float(
                 "encoding_time", [](auto obj) { return obj->encoding_time; }, "Average time to encode a frame, in milliseconds")
        .add_float_perf("ms", "", "_encoding_time");
    registry_
        .add_float(
            "frames_skipped", [](auto obj) { return obj->frames_skipped(); },
            "Frames skipped per second for any reason: client, network and server together (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_frames_skipped");
    registry_
        .add_float(
            "frames_skipped_client", [](auto obj) { return obj->frames_skipped_client; },
            "Frames skipped per second because the client could not keep up (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_frames_skipped_client");
    registry_
        .add_float(
            "frames_skipped_network", [](auto obj) { return obj->frames_skipped_network; },
            "Frames skipped per second because the network could not keep up (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_frames_skipped_network");
    registry_
        .add_float(
            "frames_skipped_server", [](auto obj) { return obj->frames_skipped_server; },
            "Frames skipped per second because the server could not keep up (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_frames_skipped_server");
    registry_.add_float(
                 "input_fps", [](auto obj) { return obj->input_fps; }, "Frames per second handed to the encoder (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_input_fps");
    registry_.add_float(
                 "output_fps", [](auto obj) { return obj->output_fps; }, "Frames per second sent to the client (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_output_fps");
    registry_.add_float(
                 "source_fps", [](auto obj) { return obj->source_fps; }, "Frames per second the session produced (needs averages=true, otherwise 0)")
        .add_float_perf("", "", "_source_fps");
    registry_.add_float(
                 "compression_ratio", [](auto obj) { return obj->compression_ratio; }, "Compression ratio of the graphics stream")
        .add_float_perf("", "", "_compression_ratio");
    registry_.add_int_var(
        "has_network", type_bool, [](auto obj) { return obj->has_network ? 1LL : 0LL; },
        "Whether the session has transport counters (rtt, bandwidth, loss); false means those keywords read 0 without having been measured");
    registry_.add_int_var(
        "has_graphics", type_bool, [](auto obj) { return obj->has_graphics ? 1LL : 0LL; },
        "Whether the session has graphics counters (frame_quality, encoding_time, frames_skipped); false means those keywords read 0 "
        "without having been measured");
  }
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

}  // namespace rds_experience_filter

void check_rds_experience(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  using rds_experience_filter::filter;
  using rds_experience_filter::filter_obj;

  // The sets kept the RemoteFX name when the RemoteFX vGPU was removed from
  // Windows (KB4570006); they are what the RDP transport and the graphics
  // pipeline publish on current Windows.
  const std::string kNetwork = "RemoteFX Network";
  const std::string kGraphics = "RemoteFX Graphics";

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);
  bool averages = false;

  filter f;
  filter_helper.add_options("", "", "", f.get_filter_syntax(), "ok");
  filter_helper.add_syntax("${status}: ${list}", "${session}: rtt ${rtt}ms, ${bandwidth}kbit/s, frame quality ${frame_quality}%", "${session}",
                           "No remote sessions found", "");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("averages", po::value<bool>(&averages)->implicit_value(true)->default_value(false),
        "Collect a second sample after one second so the per-second keywords (frames_skipped*, input_fps, output_fps, source_fps) carry real values.")
    ;
  // clang-format on
  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(f)) return;
  f.add_manual_perf("rtt");

  // The transport set is what the check is about: without it every session
  // would read rtt 0 and no rtt threshold could fire, so that is UNKNOWN even
  // when the graphics set answers.
  PDH::object_instance_values network;
  PDH::object_instance_values graphics;
  try {
    network =
        PDH::gather_object_instances(kNetwork,
                                     {"Current TCP RTT", "Current UDP RTT", "Base TCP RTT", "Base UDP RTT", "Current TCP Bandwidth", "Current UDP Bandwidth",
                                      "Loss rate", "Retransmission rate", "FEC rate", "Total Sent Bytes", "Total Received Bytes"},
                                     averages);
  } catch (const PDH::pdh_exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, counters_error(kNetwork, e));
  }
  try {
    // The network gather has already slept through the sample interval, but
    // each query needs two collections of its own for a rate.
    graphics = PDH::gather_object_instances(kGraphics,
                                            {"Average Encoding Time", "Frame Quality", "Frames Skipped/Second - Insufficient Client Resources",
                                             "Frames Skipped/Second - Insufficient Network Resources", "Frames Skipped/Second - Insufficient Server Resources",
                                             "Input Frames/Second", "Output Frames/Second", "Source Frames/Second", "Graphics Compression ratio"},
                                            averages);
  } catch (const PDH::pdh_exception &e) {
    // The transport half is still worth reporting, and has_graphics=false
    // says on every record that the graphics half was not measured. Debug
    // only: on a SKU without the set this happens on every run.
    NSC_DEBUG_MSG_STD(counters_error(kGraphics, e) + " - check_rds_experience reports the transport keywords only");
  }

  for (const filter_obj &record : check_rds_internal::merge_experience(network, graphics)) {
    f.match(std::make_shared<filter_obj>(record));
  }

  filter_helper.post_process(f);
}

// ---------------------------------------------------------------------------
// check_rds_broker — Connection Broker counterset
// ---------------------------------------------------------------------------

namespace rds_broker_filter {

struct filter_obj {
  std::string counter;
  std::string instance;
  double value = 0.0;

  // Unique per record: the instanced branch emits one record per counter per
  // instance, so the counter name alone would collide as a perfdata label
  // (graphing backends keep one series and silently drop the rest).
  std::string label() const { return instance.empty() ? counter : counter + "_" + instance; }

  std::string show() const { return counter + (instance.empty() ? "" : " (" + instance + ")") + " = " + std::to_string(static_cast<long long>(value)); }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler() {
    registry_.add_string_var("counter", [](auto obj) { return obj->counter; }, "Name of the broker counter");
    registry_.add_string_var("instance", [](auto obj) { return obj->instance; }, "Counter instance (empty for the single-instance counters)");
    registry_.add_string_var("label", [](auto obj) { return obj->label(); },
                             "Counter name suffixed with the instance name when the counterset is multi-instance (unique per record)");
    registry_.add_numbers("value", parsers::where::type_float, [](auto obj) { return static_cast<long long>(obj->value); },
                          [](auto obj) { return obj->value; }, "Value of the counter")
        .add_int_perf("", "", "");
  }
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

}  // namespace rds_broker_filter

void check_rds_broker(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  using rds_broker_filter::filter;
  using rds_broker_filter::filter_obj;

  const std::string kObject = "Remote Desktop Connection Broker Counterset";

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);
  bool averages = false;

  filter f;
  filter_helper.add_options("", "", "", f.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${list}", "${label} = ${value}", "${label}", "No Connection Broker counters found", "");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("averages", po::value<bool>(&averages)->implicit_value(true)->default_value(false),
        "Collect a second sample after one second so rate counters carry real values.")
    ;
  // clang-format on
  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(f)) return;
  f.add_manual_perf("value");

  // The counterset's counter names vary between Windows versions, so
  // enumerate whatever this broker exposes instead of hard-coding names;
  // filter/thresholds select by the `counter` keyword.
  PDH::Enumerations::Object object = PDH::Enumerations::EnumObject(kObject);
  if (!object.error.empty() || object.counters.empty()) {
    return nscapi::protobuf::functions::set_response_bad(
        *response, "Connection Broker counters (" + kObject + ") not available - is this host an RD Connection Broker?" +
                       (object.error.empty() ? "" : " (" + object.error + ")"));
  }
  const std::vector<std::string> counters(object.counters.begin(), object.counters.end());

  const auto match_instanced = [&f](const PDH::object_instance_values &values) {
    for (const auto &instance : values) {
      for (const auto &entry : instance.second) {
        auto obj = std::make_shared<filter_obj>();
        obj->counter = entry.first;
        obj->instance = instance.first;
        obj->value = entry.second;
        f.match(obj);
      }
    }
  };

  try {
    if (object.instances.empty()) {
      try {
        const std::map<std::string, double> values = PDH::gather_object_values(kObject, counters, averages);
        for (const auto &entry : values) {
          auto obj = std::make_shared<filter_obj>();
          obj->counter = entry.first;
          obj->value = entry.second;
          f.match(obj);
        }
      } catch (const PDH::pdh_exception &) {
        // A multi-instance counterset that momentarily has no instances (e.g.
        // a freshly started, idle broker) also enumerates an empty instance
        // list, and its counter paths fail without an instance specifier.
        // Retry as instanced: an empty result then renders the empty-state
        // message instead of a bogus "is the role installed?" error.
        match_instanced(PDH::gather_object_instances(kObject, counters, averages));
      }
    } else {
      match_instanced(PDH::gather_object_instances(kObject, counters, averages));
    }
  } catch (const PDH::pdh_exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, counters_error(kObject, e));
  }

  filter_helper.post_process(f);
}

}  // namespace check_rds
