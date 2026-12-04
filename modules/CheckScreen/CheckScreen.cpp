// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckScreen.h"

#include <algorithm>
#include <boost/filesystem.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <str/utf8.hpp>

#include "screen_source.hpp"

namespace sh = nscapi::settings_helper;

namespace {
const char *const kHelperName = "nscp-screen-helper.exe";
const char *const kReferencesName = "screen-references.txt";
}  // namespace

void CheckScreen::region_object::read(nscapi::settings_helper::settings_impl_interface_ptr proxy, bool oneliner, bool is_sample) {
  parent::read(proxy, oneliner, is_sample);
  // `[/settings/screen/regions] content = 0%,12%,100%,88%` is a region on
  // the primary monitor with that area and no mask.
  if (oneliner) {
    area = get_value();
    return;
  }
  sh::settings_registry settings(proxy);
  sh::path_extension root_path = settings.path(get_path());
  if (is_sample) root_path.set_sample();
  // clang-format off
  root_path.add_key()
    .add_int("monitor", sh::int_key(&monitor, 0), "MONITOR",
      "The monitor the region is on: 0 is the primary monitor, the others follow in the order Windows lists them (`nscp screen --show` lists them).")
    .add_string("area", sh::string_key(&area, "0%,0%,100%,100%"), "AREA",
      "The part of the monitor to watch, as x,y,width,height in percent of the monitor (0%,12%,100%,88% is everything below a 12% header). "
      "Percentages, so a resolution change does not move the region. Changing it makes the learned reference stale: learn the region again.")
    .add_string("mask", sh::string_key(&mask, ""), "MASK",
      "Parts of the region to ignore, for clocks, tickers and anything else that legitimately changes: x,y,width,height in percent of the "
      "region, several separated by ;. Ignored parts count for no keyword.")
    ;
  // clang-format on
  settings.register_all();
  settings.notify();
}

void CheckScreen::add_region(const std::string &key, const std::string &value) {
  try {
    regions_.add(nscapi::settings_proxy::create(get_id(), get_core()), key, value);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add screen region: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add screen region: " + key);
  }
}

bool CheckScreen::loadModuleEx(const std::string &alias, NSCAPI::moduleLoadMode) {
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("screen", alias);

  // A reload re-reads every region: start from none, or each reload would
  // keep the regions an operator deleted.
  regions_.clear();
  regions_.set_path(settings.alias().get_settings_path("regions"));

  // clang-format off
  settings.alias().add_path_to_settings()
    ("CheckScreen", "On-screen validation for kiosks and wall screens.")
    ("regions", sh::fun_values_path([this](auto key, auto value) { this->add_region(key, value); }),
      "Screen regions", "The parts of the console's screen check_screen watches, one section per region "
      "(/settings/screen/regions/<name>). Learn each region's reference with `nscp screen --learn <name>` while the screen is correct.",
      "SCREEN REGION", "A screen region: its monitor, area and mask")
    ;
  settings.alias().add_key_to_settings()
    .add_int("timeout", sh::uint_key(&timeout_, 30), "TIMEOUT",
      "Seconds a check waits for the capture helper before giving up (it normally takes well under one).")
    ;
  // clang-format on
  settings.register_all();
  settings.notify();
  regions_.add_samples(nscapi::settings_proxy::create(get_id(), get_core()));
  if (timeout_ == 0) timeout_ = 30;

  root_path_ = get_core()->expand_path("${exe-path}");
  helper_path_ = (boost::filesystem::path(root_path_) / kHelperName).string();
  references_path_ = (boost::filesystem::path(get_core()->expand_path("${data-path}")) / kReferencesName).string();

  auto regions = std::make_shared<std::vector<::check_screen::region_config>>();
  for (const auto &o : regions_.get_object_list()) {
    ::check_screen::region_config r = ::check_screen::make_region(o->get_alias(), o->monitor, o->area, o->mask);
    if (!r.error.empty()) NSC_LOG_ERROR("Screen region '" + r.name + "': " + r.error);
    regions->push_back(r);
  }
  std::sort(regions->begin(), regions->end(), [](const ::check_screen::region_config &a, const ::check_screen::region_config &b) { return a.name < b.name; });
  {
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = regions;
  }
  return true;
}

bool CheckScreen::unloadModule() {
  std::lock_guard<std::mutex> lock(mutex_);
  active_.reset();
  history_.clear();
  return true;
}

::check_screen::screen_context CheckScreen::context() {
  ::check_screen::screen_context ctx;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_) ctx.regions = *active_;
  }
  ::check_screen::launch_options launch;
  launch.helper_path = helper_path_;
  launch.root_path = root_path_;
  launch.timeout = timeout_;
  ctx.run = [launch](const std::vector<std::string> &args) { return ::check_screen::run_helper(launch, args); };
  ctx.references_path = references_path_;
  ctx.history = &history_;
  return ctx;
}

void CheckScreen::check_screen(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  ::check_screen::check_screen(request, response, context());
}

void CheckScreen::check_window(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  ::check_screen::check_window(request, response, context());
}

NSCAPI::nagiosReturn CheckScreen::commandLineExec(const int, const std::string &command, const std::list<std::string> &arguments, std::string &result) {
  if (!command.empty() && command != "screen" && command != "help") return NSCAPI::cmd_return_codes::returnIgnored;
  std::vector<std::string> args(arguments.begin(), arguments.end());
  if (command == "help") args.assign(1, "--help");
  // A command line, not a check: no query (NRPE, REST /queries, ...) reaches
  // it. The only remote path is the web console's `exec CheckScreen ...`,
  // behind the console.exec grant, which is already a remote shell.
  ::check_screen::screen_context ctx = context();
  ctx.history = nullptr;
  const int ret = ::check_screen::command_line(ctx, args, result);
  return ret == 0 ? NSCAPI::exec_return_codes::returnOK : NSCAPI::exec_return_codes::returnERROR;
}
