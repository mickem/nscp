// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_fsrm_quota.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/format_functions.hpp>
#include <str/format.hpp>
#include <str/xtos.hpp>

#ifdef WIN32
#include <win/wmi/wmi_query.hpp>
#endif

namespace fsrm_quota_check {

namespace {
std::vector<long long> sorted_thresholds(const std::vector<long long> &in) {
  std::vector<long long> out = in;
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}
}  // namespace

std::string fsrm_quota::get_thresholds() const {
  std::string out;
  for (const long long pct : sorted_thresholds(threshold_percentages)) {
    if (!out.empty()) out += ", ";
    out += str::xtos(pct);
  }
  return out;
}

long long fsrm_quota::get_threshold_reached() const {
  if (size <= 0) return 0;
  long long reached = 0;
  for (const long long pct : threshold_percentages) {
    // Exact: used/size >= pct/100, without the rounding used_pct carries.
    if (pct > 0 && used * 100 >= pct * size && pct > reached) reached = pct;
  }
  return reached;
}

std::string fsrm_quota::get_quota_state() const {
  if (size > 0 && used >= size) return "exceeded";
  if (get_threshold_reached() > 0) return "threshold";
  return "ok";
}

std::string fsrm_quota::get_size_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(size, context->get_number_format());
}
std::string fsrm_quota::get_used_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(used, context->get_number_format());
}
std::string fsrm_quota::get_free_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(get_free(), context->get_number_format());
}
std::string fsrm_quota::get_peak_used_human(parsers::where::evaluation_context context) const {
  return str::format::format_byte_units(peak_used, context->get_number_format());
}

#ifdef WIN32
namespace {
const char *const kNamespace = "root\\Microsoft\\Windows\\FSRM";

// Without the File Server Resource Manager role service the namespace does not
// exist (ConnectServer fails with WBEM_E_INVALID_NAMESPACE); an older or
// partial install may have the namespace without the class. Only consulted
// for an error raised while opening the query: WBEM_E_NOT_FOUND is also what
// IWbemClassObject::Get returns for a property a row does not have.
bool fsrm_not_installed(const wmi_impl::wmi_exception &e) {
  const HRESULT hr = e.get_code();
  return hr == WBEM_E_INVALID_NAMESPACE || hr == WBEM_E_INVALID_CLASS || hr == WBEM_E_NOT_FOUND;
}

// MSFT_FSRMQuota.Threshold is an array of embedded MSFT_FSRMQuotaThreshold
// instances, which WMI hands over as a SAFEARRAY of IUnknown (CIM_OBJECT).
// wmi_impl::row only reads scalars and arrays of scalars, so walk it here.
// Best effort: a quota whose thresholds cannot be read reports none rather
// than failing the whole check.
std::vector<long long> read_threshold_percentages(const wmi_impl::row &r) {
  std::vector<long long> out;
  CComVariant value;
  if (FAILED(r.row_obj->Get(L"Threshold", 0, &value, nullptr, nullptr))) return out;
  if (value.vt != (VT_ARRAY | VT_UNKNOWN) || value.parray == nullptr) return out;
  LONG lower = 0, upper = -1;
  if (FAILED(SafeArrayGetLBound(value.parray, 1, &lower)) || FAILED(SafeArrayGetUBound(value.parray, 1, &upper))) return out;
  for (LONG i = lower; i <= upper; ++i) {
    CComPtr<IUnknown> element;
    // For VT_UNKNOWN, SafeArrayGetElement AddRefs the element it copies out;
    // the CComPtr releases it.
    if (FAILED(SafeArrayGetElement(value.parray, &i, &element)) || !element) continue;
    CComPtr<IWbemClassObject> threshold;
    if (FAILED(element.QueryInterface(&threshold)) || !threshold) continue;
    CComVariant pct;
    if (FAILED(threshold->Get(L"Percentage", 0, &pct, nullptr, nullptr))) continue;
    if (pct.vt == VT_NULL || pct.vt == VT_EMPTY) continue;
    if (FAILED(pct.ChangeType(VT_I8))) continue;
    out.push_back(pct.llVal);
  }
  return out;
}
}  // namespace

quotas_type query() {
  quotas_type quotas;
  // Set once WMI has answered the query. Only an error before that can mean
  // "FSRM is not installed"; one after it is a real failure part way through
  // the quotas, and swallowing it would report the rows read so far as if
  // they were all of them.
  bool opened = false;
  try {
    // SELECT * rather than a column list: a property this Windows version does
    // not have would fail the whole query, and that failure would be
    // indistinguishable from "no quotas" to anyone reading the result.
    wmi_impl::query q("SELECT * FROM MSFT_FSRMQuota", kNamespace, "", "");
    wmi_impl::row_enumerator rows = q.execute();
    bool more = rows.has_next();
    opened = true;
    for (; more; more = rows.has_next()) {
      const wmi_impl::row &r = rows.get_next();
      fsrm_quota quota;
      quota.path = r.get_string_or_empty("Path");
      quota.description = r.get_string_or_empty("Description");
      quota.template_name = r.get_string_or_empty("Template");
      // Size and Usage are uint64, which WMI hands over as strings; get_int
      // converts them and throws for a NULL rather than inventing a zero.
      quota.size = r.get_int("Size");
      quota.used = r.get_int("Usage");
      quota.peak_used = r.get_int_or("PeakUsage", 0);
      quota.soft_limit = r.get_int_or("SoftLimit", 0) != 0;
      quota.disabled = r.get_int_or("Disabled", 0) != 0;
      quota.matches_template = r.get_int_or("MatchesTemplate", 0) != 0;
      quota.threshold_percentages = read_threshold_percentages(r);
      quotas.push_back(quota);
    }
  } catch (const wmi_impl::wmi_exception &e) {
    // No FSRM role: no quotas, reported through the empty state. Anything
    // else (access denied, the FSRM service not answering, a quota row that
    // cannot be read) is a real failure and must not read as "no quotas" -
    // nor as a shorter list of quotas.
    if (opened || !fsrm_not_installed(e)) throw;
  }
  return quotas;
}
#else
quotas_type query() { return {}; }
#endif

namespace check {

typedef fsrm_quota filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj>> native_context;
struct filter_obj_handler : native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

filter_obj_handler::filter_obj_handler() {
  using parsers::where::type_bool;
  using parsers::where::type_size;
  registry_.add_string_var("path", &filter_obj::get_path, "Folder the quota applies to")
      .add_string_var("description", &filter_obj::get_description, "Quota description")
      .add_string_var("template", &filter_obj::get_template, "Name of the quota template the quota was created from (empty if none)")
      .add_string_var("thresholds", &filter_obj::get_thresholds, "Notification thresholds configured on the quota, ascending percentages (e.g. 85, 95)")
      .add_string_var("quota_state", &filter_obj::get_quota_state,
                      "exceeded when usage has reached the limit, threshold when a configured notification threshold is reached, otherwise ok");

  // Distinct perf suffixes so co-referenced metrics each get their own series
  // ('<path>_used', ...) instead of collapsing onto the shared ${path} alias.
  registry_.add_int_var("size", type_size, &filter_obj::get_size, "Quota limit in bytes (takes units, e.g. size < 10G)")
      .add_int_perf("B", "", "_size")
      .add_int_var("used", type_size, &filter_obj::get_used, "Bytes charged to the quota (takes units, e.g. used > 9G)")
      .add_int_perf("B", "", "_used")
      .add_int_var("free", type_size, &filter_obj::get_free, "Bytes left before the limit, 0 when over it (takes units, e.g. free < 1G)")
      .add_int_perf("B", "", "_free")
      .add_int_var("peak_used", type_size, &filter_obj::get_peak_used, "Highest usage recorded for the quota in bytes")
      .add_int_perf("B", "", "_peak_used")
      .add_int_var("used_pct", &filter_obj::get_used_pct, "Percentage of the quota limit in use (above 100 for a soft quota over its limit)")
      .add_int_perf("%", "", "_used_pct")
      .add_int_var("free_pct", &filter_obj::get_free_pct, "Percentage of the quota limit still free")
      .add_int_perf("%", "", "_free_pct")
      .add_int_var("threshold_reached", &filter_obj::get_threshold_reached,
                   "Highest configured notification threshold (percent) the usage has reached, 0 if none")
      .no_perf();
  registry_.add_int_var("soft_limit", type_bool, &filter_obj::get_soft_limit, "1 for a soft quota (monitoring only: writes past the limit are not blocked)")
      .no_perf()
      .add_int_var("disabled", type_bool, &filter_obj::get_disabled, "1 if the quota is disabled")
      .no_perf()
      .add_int_var("matches_template", type_bool, &filter_obj::get_matches_template, "1 if the quota still matches the template it was created from")
      .no_perf();

  registry_.add_human_string_context("size", &filter_obj::get_size_human, "")
      .add_human_string_context("used", &filter_obj::get_used_human, "")
      .add_human_string_context("free", &filter_obj::get_free_human, "")
      .add_human_string_context("peak_used", &filter_obj::get_peak_used_human, "");

  parsers::where::format_functions::register_format_functions(registry_);
}

namespace {
void run(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
         const std::function<quotas_type()> &source) {
  modern_filter::data_container mdata;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, mdata);

  filter_type filter;
  // Disabled quotas are skipped by default: they enforce and notify nothing.
  // empty_state = "ok": a server without FSRM, or without quotas, is not a
  // problem in itself.
  filter_helper.add_options("used_pct > 85", "used_pct > 95", "disabled = 0", filter.get_filter_syntax(), "ok");
  filter_helper.add_short_threshold("used_pct", modern_filter::shorthand::above, modern_filter::shorthand::unit_percent_number, "85", "95");
  filter_helper.add_syntax("${status}: ${problem_list}", "${path}: ${used}/${size} used (${used_pct}%)", "${path}", "%(status): No FSRM quotas found",
                           "%(status): All %(count) quota(s) are ok.");

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;

  for (const fsrm_quota &q : source()) {
    std::shared_ptr<filter_obj> record(new filter_obj(q));
    filter.match(record);
  }
  filter_helper.post_process(filter);
}
}  // namespace

void check_fsrm_quota_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                           const quotas_type &quotas) {
  run(request, response, [&quotas]() { return quotas; });
}

void check_fsrm_quota(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  run(request, response, &query);
}

}  // namespace check

}  // namespace fsrm_quota_check
