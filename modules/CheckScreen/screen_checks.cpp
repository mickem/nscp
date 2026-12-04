// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "screen_checks.hpp"

#include <algorithm>
#include <cctype>
#include <boost/filesystem.hpp>
#include <boost/program_options.hpp>
#include <ctime>
#include <memory>
#include <nscapi/nscapi_helper.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <sstream>

namespace po = boost::program_options;

namespace check_screen {

const char *const kNoSession = "No interactive console session";

namespace {

long long now_of(const screen_context &ctx) { return ctx.now ? ctx.now() : static_cast<long long>(std::time(nullptr)); }

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// The state a check reports when there is nobody at the console. UNKNOWN
// unless the caller raised it: on a kiosk nobody being logged in is itself
// the fault, which is what `no-session=critical` is for.
bool parse_no_session_state(const std::string &text, NSCAPI::nagiosReturn &out) {
  const std::string s = lower(text);
  if (s == "ok" || s == "warning" || s == "critical" || s == "unknown") {
    out = nscapi::plugin_helper::translateReturn(s);
    return true;
  }
  return false;
}

void report_no_session(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                       const NSCAPI::nagiosReturn state, const std::string &message) {
  response->clear_lines();
  nscapi::protobuf::functions::append_simple_query_response_payload(response, request.command(), state, message);
}

const char *const kNoSessionHelp =
    "State to return when nobody is logged in at the console, the console is locked, or the agent cannot reach the console session: ok, warning, "
    "critical or unknown. On a kiosk nobody being logged in is itself a fault; raise it to critical there.";

}  // namespace

std::string region_config::geometry() const {
  std::ostringstream ss;
  ss << monitor << '|' << to_string(area) << '|' << mask_text;
  return ss.str();
}

region_config make_region(const std::string &name, const int monitor, const std::string &area, const std::string &mask) {
  region_config r;
  r.name = name;
  r.monitor = monitor;
  r.mask_text = mask;
  std::string error;
  if (monitor < 0 || monitor >= static_cast<int>(protocol::kMaxMonitors)) {
    std::ostringstream ss;
    ss << "invalid monitor " << monitor << " (the first monitor is 0)";
    r.error = ss.str();
    return r;
  }
  if (!parse_rect(area.empty() ? "0,0,100,100" : area, r.area, error)) {
    r.error = "invalid area: " + error;
    return r;
  }
  std::vector<rect_pct> masks;
  if (!parse_rects(mask, masks, error)) {
    r.error = "invalid mask: " + error;
    return r;
  }
  r.mask = mask_cells(masks);
  if (r.mask.all()) r.error = "the mask covers the whole region, so there is nothing left to measure";
  return r;
}

bool capture(const screen_context &ctx, const protocol::capture_request &request, protocol::helper_output &out, helper_run &run) {
  if (!ctx.run) {
    run.status = helper_run::failed;
    run.message = "Screen capture is not supported on this platform";
    return false;
  }
  run = ctx.run(protocol::build_capture_args(request));
  if (run.status != helper_run::ok) return false;
  std::string error;
  if (!protocol::parse_output(run.output, out, error)) {
    run.status = helper_run::failed;
    run.message = error;
    return false;
  }
  return true;
}

region_values measure(const region_config &region, const protocol::region_result &captured, const reference_store &refs, change_tracker *history,
                      const long long now) {
  region_values v;
  v.region = region.name;
  v.monitor = region.monitor;
  v.width = captured.width;
  v.height = captured.height;
  v.brightness = brightness(captured.sig, region.mask);
  v.uniformity = uniformity(captured.sig, region.mask);
  v.dominant_color = dominant_color(captured.sig, region.mask);
  const reference *ref = refs.find(region.name, region.monitor, region.area_key());
  v.has_reference = ref != nullptr;
  v.similarity = ref != nullptr ? similarity(captured.sig, ref->sig, region.mask) : 0;
  v.unchanged_for = history != nullptr ? history->observe(region.name, region.geometry(), captured.sig, region.mask, now) : 0;
  return v;
}

namespace screen_filter {

struct filter_obj {
  region_values v;
  explicit filter_obj(region_values v) : v(std::move(v)) {}
  std::string show() const { return v.region; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler() {
    using parsers::where::type_bool;
    using parsers::where::type_int;
    registry_.add_string_var("region", [](auto obj) { return obj->v.region; }, "Configured name of the region");
    registry_
        .add_int_var(
            "similarity", type_int, [](auto obj) { return obj->v.similarity; },
            "How closely the region matches its learned reference, 0-100: the share of the region that still looks like it did when it was learned. "
            "0 when the region has no reference (see has_reference)")
        .add_int_perf("%", "", "_similarity");
    registry_
        .add_int_var(
            "brightness", type_int, [](auto obj) { return obj->v.brightness; }, "Mean luminance of the region, 0-100; near 0 is a black screen")
        .add_int_perf("%", "", "_brightness");
    registry_
        .add_int_var(
            "uniformity", type_int, [](auto obj) { return obj->v.uniformity; },
            "How close the region is to a single flat colour, 0-100; high on blank and error pages")
        .add_int_perf("%", "", "_uniformity");
    registry_.add_string_var(
        "dominant_color", [](auto obj) { return obj->v.dominant_color; },
        "Named bucket of the most common colour: black, white, grey, red, orange, yellow, green, cyan, blue, purple or magenta");
    registry_
        .add_int_var(
            "unchanged_for", type_int, [](auto obj) { return obj->v.unchanged_for; },
            "Seconds since the region was last seen to change, measured between captures (so its resolution is the check interval); 0 on the first "
            "capture after the agent started or the region was reconfigured")
        .add_int_perf("s", "", "_unchanged_for");
    registry_.add_int_var(
        "has_reference", type_bool, [](auto obj) { return obj->v.has_reference ? 1LL : 0LL; },
        "True when a reference has been learned for the region with its current monitor and area (nscp screen --learn)")
        .no_perf();
    registry_.add_int_var("monitor", type_int, [](auto obj) { return static_cast<long long>(obj->v.monitor); }, "Monitor the region is on (0 is the primary)")
        .no_perf();
    registry_.add_int_var("width", type_int, [](auto obj) { return obj->v.width; }, "Width of the captured region in pixels")
        .no_perf();
    registry_.add_int_var("height", type_int, [](auto obj) { return obj->v.height; }, "Height of the captured region in pixels")
        .no_perf();
  }
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

}  // namespace screen_filter

void check_screen(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                  const screen_context &ctx) {
  using screen_filter::filter;
  using screen_filter::filter_obj;

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);
  std::vector<std::string> wanted;
  std::string no_session = "unknown";

  filter f;
  filter_helper.add_options("has_reference = 0", "brightness < 3 or (has_reference = 1 and similarity < 70)", "", f.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${problem_list}", "${region}: similarity ${similarity}%, brightness ${brightness}%, ${dominant_color}", "${region}",
                           "No screen regions", "%(status): %(list)");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("region", po::value<std::vector<std::string> >(&wanted),
      "Region to check, by its name under /settings/screen/regions. Repeat it for more than one; leave it out to check every configured region.")
    ("no-session", po::value<std::string>(&no_session)->default_value("unknown"), kNoSessionHelp)
    ;
  // clang-format on
  if (!filter_helper.parse_options()) return;
  NSCAPI::nagiosReturn no_session_state = NSCAPI::query_return_codes::returnUNKNOWN;
  if (!parse_no_session_state(no_session, no_session_state))
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid no-session: " + no_session + " (use ok, warning, critical or unknown)");

  if (ctx.regions.empty())
    return nscapi::protobuf::functions::set_response_bad(*response, "No screen regions are configured: add one under /settings/screen/regions");

  std::vector<region_config> selected;
  if (wanted.empty()) {
    selected = ctx.regions;
  } else {
    for (const std::string &name : wanted) {
      const auto it = std::find_if(ctx.regions.begin(), ctx.regions.end(), [&name](const region_config &r) { return r.name == name; });
      if (it == ctx.regions.end()) return nscapi::protobuf::functions::set_response_bad(*response, "Unknown region: " + name);
      if (std::find_if(selected.begin(), selected.end(), [&name](const region_config &r) { return r.name == name; }) == selected.end())
        selected.push_back(*it);
    }
  }
  for (const region_config &r : selected) {
    if (!r.error.empty()) return nscapi::protobuf::functions::set_response_bad(*response, "Region '" + r.name + "': " + r.error);
  }

  if (!filter_helper.build_filter(f)) return;

  reference_store refs;
  std::string error;
  if (!refs.load(ctx.references_path, error)) return nscapi::protobuf::functions::set_response_bad(*response, error);

  protocol::capture_request req;
  for (const region_config &r : selected) {
    protocol::region_request rr;
    rr.name = r.name;
    rr.monitor = r.monitor;
    rr.area = r.area;
    req.regions.push_back(rr);
  }
  protocol::helper_output out;
  helper_run run;
  if (!capture(ctx, req, out, run)) {
    if (run.status == helper_run::no_session) return report_no_session(request, response, no_session_state, run.message);
    return nscapi::protobuf::functions::set_response_bad(*response, "Screen capture failed: " + run.message);
  }
  // On the lock screen (or a UAC prompt on the secure desktop) a capture
  // shows whatever Windows draws there, not the application: comparing that
  // would only produce a misleading score.
  if (!out.desktop.empty() && lower(out.desktop) != "default")
    return report_no_session(request, response, no_session_state,
                             std::string(kNoSession) + ": the console is locked or showing a secure desktop (" + out.desktop + ")");

  const long long now = now_of(ctx);
  for (const region_config &r : selected) {
    const auto it = std::find_if(out.regions.begin(), out.regions.end(), [&r](const protocol::region_result &c) { return c.name == r.name; });
    if (it == out.regions.end()) return nscapi::protobuf::functions::set_response_bad(*response, "The capture helper returned nothing for region " + r.name);
    if (!it->ok) return nscapi::protobuf::functions::set_response_bad(*response, "Region '" + r.name + "': " + it->error);
    f.match(std::make_shared<filter_obj>(measure(r, *it, refs, ctx.history, now)));
  }
  filter_helper.post_process(f);
}

namespace window_filter {

struct filter_obj {
  protocol::window_info w;
  explicit filter_obj(protocol::window_info w) : w(std::move(w)) {}
  std::string show() const { return w.process + ": " + w.title; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler() {
    using parsers::where::type_bool;
    using parsers::where::type_int;
    registry_.add_string_var("title", [](auto obj) { return obj->w.title; }, "Window title");
    registry_.add_string_var(
        "process", [](auto obj) { return obj->w.process; }, "Executable name of the owning process (empty when the agent may not read it)");
    registry_.add_string_var("class", [](auto obj) { return obj->w.window_class; }, "Window class name");
    registry_.add_int_var("pid", type_int, [](auto obj) { return static_cast<long long>(obj->w.pid); }, "Process id of the owning process")
        .no_perf();
    registry_.add_int_var(
        "is_foreground", type_bool, [](auto obj) { return obj->w.foreground ? 1LL : 0LL; }, "True for the window that has input focus")
        .no_perf();
    registry_.add_int_var(
        "is_dialog", type_bool, [](auto obj) { return obj->w.dialog ? 1LL : 0LL; }, "True for a standard dialog box (window class #32770)")
        .no_perf();
    registry_.add_int_var(
        "is_hung", type_bool, [](auto obj) { return obj->w.hung ? 1LL : 0LL; }, "True when Windows reports the window as not responding")
        .no_perf();
    registry_.add_int_var(
        "is_topmost", type_bool, [](auto obj) { return obj->w.topmost ? 1LL : 0LL; }, "True for a window flagged always-on-top")
        .no_perf();
    registry_.add_int_var(
        "is_fullscreen", type_bool, [](auto obj) { return obj->w.fullscreen ? 1LL : 0LL; }, "True when the window covers its whole monitor")
        .no_perf();
    registry_.add_int_var(
        "monitor", type_int, [](auto obj) { return static_cast<long long>(obj->w.monitor); },
        "Monitor the window is mostly on (0 is the primary), -1 when it is on none")
        .no_perf();
  }
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

}  // namespace window_filter

void check_window(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                  const screen_context &ctx) {
  using window_filter::filter;
  using window_filter::filter_obj;

  modern_filter::data_container data;
  modern_filter::cli_helper<filter> filter_helper(request, response, data);
  std::string no_session = "unknown";

  filter f;
  // An empty result is the normal answer to "filter=is_dialog = 1", so it
  // is ok unless the caller says otherwise.
  filter_helper.add_options("is_dialog = 1", "is_hung = 1", "", f.get_filter_syntax(), "ok");
  filter_helper.add_syntax("${status}: ${problem_list}", "${process}: ${title}", "${process}", "No matching windows", "%(status): %(count) window(s) ok");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("no-session", po::value<std::string>(&no_session)->default_value("unknown"), kNoSessionHelp)
    ;
  // clang-format on
  if (!filter_helper.parse_options()) return;
  NSCAPI::nagiosReturn no_session_state = NSCAPI::query_return_codes::returnUNKNOWN;
  if (!parse_no_session_state(no_session, no_session_state))
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid no-session: " + no_session + " (use ok, warning, critical or unknown)");
  if (!filter_helper.build_filter(f)) return;

  protocol::capture_request req;
  req.windows = true;
  protocol::helper_output out;
  helper_run run;
  if (!capture(ctx, req, out, run)) {
    if (run.status == helper_run::no_session) return report_no_session(request, response, no_session_state, run.message);
    return nscapi::protobuf::functions::set_response_bad(*response, "Window listing failed: " + run.message);
  }
  // Unlike check_screen, a locked console still lists its windows (they are
  // still there, only not shown), so the lock is not a no-session here;
  // no window is in the foreground then.
  for (const protocol::window_info &w : out.windows) f.match(std::make_shared<filter_obj>(w));
  filter_helper.post_process(f);
}

namespace {

std::string format_region_line(const region_config &r, const protocol::region_result *captured, const region_values *v, const reference_store &refs) {
  std::ostringstream ss;
  ss << "  " << r.name << ": monitor " << r.monitor << ", area " << to_string(r.area);
  if (!r.mask_text.empty()) ss << ", mask " << r.mask_text;
  ss << "\n";
  if (!r.error.empty()) {
    ss << "    invalid: " << r.error << "\n";
    return ss.str();
  }
  if (captured == nullptr) {
    ss << "    not captured\n";
    return ss.str();
  }
  if (!captured->ok) {
    ss << "    capture failed: " << captured->error << "\n";
    return ss.str();
  }
  ss << "    " << v->width << "x" << v->height << " px, brightness " << v->brightness << ", uniformity " << v->uniformity << ", dominant_color "
     << v->dominant_color;
  if (v->has_reference)
    ss << ", similarity " << v->similarity;
  else if (refs.find_any(r.name) != nullptr)
    ss << ", reference stale (learned for another monitor or area: learn again)";
  else
    ss << ", no reference (nscp screen --learn " << r.name << ")";
  ss << "\n";
  return ss.str();
}

}  // namespace

namespace {
std::string describe(const po::options_description &desc) {
  std::ostringstream ss;
  ss << desc;
  return ss.str();
}
}  // namespace

int command_line(const screen_context &ctx, const std::vector<std::string> &args, std::string &result) {
  std::vector<std::string> learn, forget;
  std::string snapshot, snapshot_region;
  int snapshot_monitor = 0;
  po::options_description desc("nscp screen: learn references and inspect what CheckScreen sees");
  // clang-format off
  desc.add_options()
    ("help,h", "Show this help")
    ("show", "Capture every configured region and print its live keyword values, the monitors and the windows: what thresholds are chosen from")
    ("learn", po::value<std::vector<std::string> >(&learn),
      "Store the region's current signature as its reference. Run it while the screen shows the correct content. Repeatable.")
    ("learn-all", "Learn every configured region")
    ("forget", po::value<std::vector<std::string> >(&forget), "Remove the region's reference. Repeatable.")
    ("snapshot", po::value<std::string>(&snapshot),
      "Write a real screenshot to this local .bmp file, to help place regions: the whole monitor, or one region with --region. The only command that "
      "produces an image; nothing else stores or sends one.")
    ("region", po::value<std::string>(&snapshot_region), "With --snapshot: write exactly this region")
    ("monitor", po::value<int>(&snapshot_monitor)->default_value(0), "With --snapshot: the monitor to write (0 is the primary)")
    ;
  // clang-format on
  po::variables_map vm;
  try {
    po::store(po::command_line_parser(args).options(desc).run(), vm);
    po::notify(vm);
  } catch (const std::exception &e) {
    result = std::string("Invalid arguments: ") + e.what() + "\n" + describe(desc);
    return 1;
  }
  const bool show = vm.count("show") > 0;
  const bool learn_all = vm.count("learn-all") > 0;
  if (vm.count("help") || (!show && !learn_all && learn.empty() && forget.empty() && snapshot.empty())) {
    result = describe(desc);
    return vm.count("help") ? 0 : 1;
  }

  std::ostringstream ss;
  reference_store refs;
  std::string error;
  if (!refs.load(ctx.references_path, error)) {
    result = error;
    return 1;
  }

  if (!snapshot.empty()) {
    protocol::snapshot_request req;
    // Absolute here: the helper starts in the agent's installation folder,
    // not in the folder this command was typed in.
    req.path = boost::filesystem::absolute(boost::filesystem::path(snapshot)).string();
    req.monitor = snapshot_monitor;
    if (!snapshot_region.empty()) {
      const auto it = std::find_if(ctx.regions.begin(), ctx.regions.end(), [&](const region_config &r) { return r.name == snapshot_region; });
      if (it == ctx.regions.end()) {
        result = "Unknown region: " + snapshot_region;
        return 1;
      }
      if (!it->error.empty()) {
        result = "Region '" + it->name + "': " + it->error;
        return 1;
      }
      req.monitor = it->monitor;
      req.area = it->area;
      req.has_area = true;
    }
    if (!ctx.run) {
      result = "Screen capture is not supported on this platform";
      return 1;
    }
    const helper_run run = ctx.run(protocol::build_snapshot_args(req));
    protocol::helper_output out;
    if (run.status != helper_run::ok) {
      result = "Snapshot failed: " + run.message;
      return 1;
    }
    if (!protocol::parse_output(run.output, out, error)) {
      result = "Snapshot failed: " + error;
      return 1;
    }
    ss << "Wrote " << (out.snapshot.empty() ? snapshot : out.snapshot) << "\n";
  }

  // Learning needs a capture of the regions; so does --show.
  std::vector<std::string> to_learn = learn;
  if (learn_all) {
    for (const region_config &r : ctx.regions) to_learn.push_back(r.name);
  }
  for (const std::string &name : to_learn) {
    const auto it = std::find_if(ctx.regions.begin(), ctx.regions.end(), [&name](const region_config &r) { return r.name == name; });
    if (it == ctx.regions.end()) {
      result = "Unknown region: " + name + " (configure it under /settings/screen/regions first)";
      return 1;
    }
    if (!it->error.empty()) {
      result = "Region '" + it->name + "': " + it->error;
      return 1;
    }
  }
  if (learn_all && to_learn.empty()) {
    result = "No screen regions are configured: add one under /settings/screen/regions";
    return 1;
  }

  bool changed = false;
  for (const std::string &name : forget) {
    if (refs.erase(name)) {
      ss << "Forgot the reference of " << name << "\n";
      changed = true;
    } else {
      ss << "No reference stored for " << name << "\n";
    }
  }

  if (show || !to_learn.empty()) {
    protocol::capture_request req;
    req.windows = show;
    for (const region_config &r : ctx.regions) {
      const bool wanted = show || std::find(to_learn.begin(), to_learn.end(), r.name) != to_learn.end();
      if (!wanted || !r.error.empty()) continue;
      protocol::region_request rr;
      rr.name = r.name;
      rr.monitor = r.monitor;
      rr.area = r.area;
      req.regions.push_back(rr);
    }
    protocol::helper_output out;
    helper_run run;
    if (!capture(ctx, req, out, run)) {
      result = ss.str() + "Capture failed: " + run.message;
      return 1;
    }
    if (!out.desktop.empty() && lower(out.desktop) != "default") {
      result = ss.str() + "The console is locked or showing a secure desktop (" + out.desktop + "): unlock it first";
      return 1;
    }
    for (const std::string &name : to_learn) {
      const auto cfg = std::find_if(ctx.regions.begin(), ctx.regions.end(), [&name](const region_config &r) { return r.name == name; });
      const auto it = std::find_if(out.regions.begin(), out.regions.end(), [&name](const protocol::region_result &c) { return c.name == name; });
      if (it == out.regions.end() || !it->ok) {
        result = ss.str() + "Failed to capture " + name + (it == out.regions.end() ? std::string() : ": " + it->error);
        return 1;
      }
      reference ref;
      ref.monitor = cfg->monitor;
      ref.area = cfg->area_key();
      ref.sig = it->sig;
      refs.set(name, ref);
      changed = true;
      ss << "Learned " << name << " (" << it->width << "x" << it->height << " px)\n";
    }
    if (changed && !refs.save(ctx.references_path, error)) {
      result = ss.str() + error;
      return 1;
    }
    changed = false;
    if (show) {
      ss << "Session " << out.session << ", desktop " << (out.desktop.empty() ? "unknown" : out.desktop) << "\n";
      ss << "Monitors:\n";
      for (const protocol::monitor_info &m : out.monitors) {
        ss << "  " << m.index << ": " << m.rect.width << "x" << m.rect.height << " at " << m.rect.left << "," << m.rect.top << (m.primary ? " (primary)" : "")
           << "\n";
      }
      ss << "Regions:\n";
      if (ctx.regions.empty()) ss << "  none configured (add one under /settings/screen/regions)\n";
      for (const region_config &r : ctx.regions) {
        const auto it = std::find_if(out.regions.begin(), out.regions.end(), [&r](const protocol::region_result &c) { return c.name == r.name; });
        const protocol::region_result *captured = it == out.regions.end() ? nullptr : &*it;
        region_values v;
        if (captured != nullptr && captured->ok) v = measure(r, *captured, refs, nullptr, 0);
        ss << format_region_line(r, captured, &v, refs);
      }
      ss << "Windows:\n";
      for (const protocol::window_info &w : out.windows) {
        ss << "  " << (w.process.empty() ? "?" : w.process) << ": " << w.title << " [" << w.window_class << "]";
        if (w.foreground) ss << " foreground";
        if (w.dialog) ss << " dialog";
        if (w.hung) ss << " hung";
        if (w.topmost) ss << " topmost";
        if (w.fullscreen) ss << " fullscreen";
        ss << "\n";
      }
    }
  }
  if (changed && !refs.save(ctx.references_path, error)) {
    result = ss.str() + error;
    return 1;
  }
  result = ss.str();
  return 0;
}

}  // namespace check_screen
