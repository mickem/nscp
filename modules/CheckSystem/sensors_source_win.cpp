// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The hardware sensors on Windows, from a helper the operator runs. Two ways
// in: the WMI provider of LibreHardwareMonitor or OpenHardwareMonitor, and
// LibreHardwareMonitor's own web server (data.json), which is the only one its
// current releases still have.
//
// The WMI provider is decoupled - its namespace outlives the helper, its
// instances do not - so an existing namespace with no Sensor instance means
// that the helper is not running, or that the copy which is running is a
// release without the provider and the namespace is what an older one left.

#include <boost/algorithm/string/trim.hpp>
#include <bytes/base64.hpp>
#include <net/http/client.hpp>
#include <str/utf8.hpp>
#include <win/com_helpers.hpp>
#include <win/wmi/wmi_query.hpp>

#include "check_sensors.hpp"

namespace sensors_check {

namespace {

struct provider {
  const char *name;
  const char *wmi_namespace;
};

// LibreHardwareMonitor, then OpenHardwareMonitor: read_sensors() says why.
const provider providers[] = {
    {"LibreHardwareMonitor", "root\\LibreHardwareMonitor"},
    {"OpenHardwareMonitor", "root\\OpenHardwareMonitor"},
};

std::string get_s(const wmi_impl::row &r, const char *col) { return boost::trim_copy(r.get_string_or_empty(col)); }

// What one provider answered: `error` is empty when the queries ran.
struct provider_answer {
  std::vector<sensor_row> rows;
  std::map<std::string, std::string> hardware;
  bool missing;  // the namespace is not there: the helper was never installed
  std::string error;

  provider_answer() : missing(false) {}
};

provider_answer ask(const provider &p) {
  provider_answer out;
  try {
    {
      wmi_impl::query q("select Identifier, Name, SensorType, Value, Parent from Sensor", p.wmi_namespace, "", "");
      wmi_impl::row_enumerator rows = q.execute();
      while (rows.has_next()) {
        const wmi_impl::row &r = rows.get_next();
        sensor_row row;
        row.identifier = get_s(r, "Identifier");
        row.name = get_s(r, "Name");
        row.sensor_type = get_s(r, "SensorType");
        row.parent = get_s(r, "Parent");
        try {
          row.value = r.get_float_opt("Value");
        } catch (const wmi_impl::wmi_exception &) {
          // A reading that is not a number is no reading; the row is dropped.
        }
        out.rows.push_back(row);
      }
    }
    // The chip names are decoration: without them a sensor is named after
    // its parent's identifier, so a failure here does not fail the read.
    try {
      wmi_impl::query q("select Identifier, Name from Hardware", p.wmi_namespace, "", "");
      wmi_impl::row_enumerator rows = q.execute();
      while (rows.has_next()) {
        const wmi_impl::row &r = rows.get_next();
        out.hardware[get_s(r, "Identifier")] = get_s(r, "Name");
      }
    } catch (const wmi_impl::wmi_exception &) {
    }
  } catch (const wmi_impl::wmi_exception &e) {
    out.missing = e.get_code() == WBEM_E_INVALID_NAMESPACE;
    out.error = e.reason();
  }
  return out;
}

// The web server is on the loopback interface of the same host: a helper
// that does not answer within this is not going to.
const unsigned int web_timeout_seconds = 5;

// An OS error text is in the ANSI code page, and newer Boost appends the
// source location of the throw in brackets, which is a build path.
std::string describe(const std::exception &e) {
  std::string msg = utf8::utf8_from_native(e.what());
  if (!msg.empty() && msg.back() == ']') {
    const std::string::size_type open = msg.rfind('[');
    if (open != std::string::npos) msg.erase(open);
  }
  return boost::trim_copy(msg);
}

// What the web server answered: `error` is empty when a document was read.
struct web_answer {
  web_rows data;
  std::string error;
};

web_answer ask_web(const web_config &web, const web_target &url) {
  web_answer out;
  try {
    http::http_client_options options(url.protocol, "", "none", "");
    options.timeout_seconds_ = web_timeout_seconds;
    http::simple_client client(options);
    http::request rq("GET", url.host + ":" + url.port, url.path);
    rq.add_header("Accept", "application/json");
    if (!web.user.empty() || !web.password.empty()) rq.add_header("Authorization", "Basic " + bytes::base64_encode(web.user + ":" + web.password));
    const http::response resp = client.fetch(url.host, url.port, rq);
    if (resp.status_code_ == 401 || resp.status_code_ == 403) {
      out.error = "refused the request (HTTP " + std::to_string(resp.status_code_) + ", check the user and password)";
    } else if (resp.status_code_ < 200 || resp.status_code_ >= 300) {
      out.error = "answered HTTP " + std::to_string(resp.status_code_);
    } else {
      out.data = rows_from_data_json(resp.payload_);
    }
  } catch (const std::exception &e) {
    out.error = "could not be read (" + describe(e) + ")";
  }
  return out;
}

}  // namespace

readout read_sensors(const web_config &web) {
  readout out;
  // Scoped COM init (tolerates an apartment already initialised elsewhere).
  const com_helper::mta_scope com;

  const std::string nothing_to_report = "publishes no fan, voltage or clock sensor";
  // The sensors of one WMI provider, or why it has none to give.
  const auto from_wmi = [&out, &nothing_to_report](const provider &p) -> std::string {
    const provider_answer answer = ask(p);
    if (answer.missing) return "is not registered";
    if (!answer.error.empty()) return "could not be queried (" + answer.error + ")";
    if (answer.rows.empty()) return "publishes no sensors (the helper is not running, or is a version without the provider)";
    out.sensors = sensors_from_rows(answer.rows, answer.hardware, p.name);
    return out.sensors.empty() ? nothing_to_report : "";
  };

  // LibreHardwareMonitor first: it is the maintained one, and a machine that
  // has both is running it for the hardware the older helper does not know.
  // Its WMI provider before its web server: where that one answers there is
  // nothing to gain from a second question, and a host that still runs such
  // a release does not pay for a refused connection on every check.
  const provider &libre = providers[0];
  const provider &open = providers[1];

  std::string why = std::string(libre.name) + "'s WMI provider ";
  std::string reason = from_wmi(libre);
  if (reason.empty()) return out;
  why += reason;

  // The address is never repeated as it was written: only the parsed form,
  // which cannot hold a credential, goes into a message.
  const web_target target = parse_web_url(web.url);
  if (web.url.empty()) {
    why += ", its web server is not asked ('web server url' is empty)";
  } else if (!target.error.empty()) {
    why += ", its web server is not asked ('web server url' " + target.error + ")";
  } else {
    why += ", its web server at " + target.display + " ";
    const web_answer answer = ask_web(web, target);
    if (!answer.error.empty()) {
      why += answer.error;
    } else if (answer.data.rows.empty()) {
      why += "has no sensors (is that LibreHardwareMonitor?)";
    } else {
      out.sensors = sensors_from_rows(answer.data.rows, answer.data.hardware, libre.name);
      if (!out.sensors.empty()) return out;
      why += nothing_to_report;
    }
  }

  reason = from_wmi(open);
  if (reason.empty()) return out;
  why += std::string(", ") + open.name + "'s WMI provider " + reason;

  out.unavailable = why + " (run LibreHardwareMonitor elevated with its remote web server switched on, or a helper version that has a WMI provider)";
  return out;
}

}  // namespace sensors_check
