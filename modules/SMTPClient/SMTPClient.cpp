// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "SMTPClient.h"

#include <boost/program_options.hpp>
#include <ctime>
#include <memory>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/settings/helper.hpp>
#include <set>
#include <str/utils.hpp>

#include "smtp_client.hpp"
#include "smtp_handler.hpp"

/**
 * Default c-tor
 * @return
 */
SMTPClient::settings_state::settings_state()
    : handler(std::make_shared<smtp_client::smtp_client_handler>()), client("smtp", handler, std::make_shared<smtp_handler::options_reader_impl>()) {}

SMTPClient::SMTPClient() : state_(std::make_shared<settings_state>()) {}

/**
 * Default d-tor
 * @return
 */
SMTPClient::~SMTPClient() { stop_notifiers(); }

namespace {
// The notification policy of a configured target: its seven keys as the
// settings have them, never as a request does.
client::notify::policy policy_of(const client::destination_container &target, std::string &problems) {
  return client::notify::parse_policy(target.get_string_data("notify"), target.get_string_data("confirm"), target.get_string_data("remind every"),
                                      target.get_string_data("minimum status"), target.get_string_data("forget after"),
                                      target.get_string_data("notify removed"), target.get_string_data("heartbeat"), problems);
}

// A target's `include context`, read like its policy: from the target as it
// is configured, before anything a request carries is applied to it. A value
// that is not known is no context, and is said in `problems`.
smtp_client::context_mode context_of(const client::destination_container &target, std::string &problems) {
  smtp_client::context_mode mode = smtp_client::context_mode::none;
  const std::string asked = target.get_string_data("include context");
  if (!smtp_client::parse_context_mode(asked, mode))
    problems = "include context = " + asked + " is not known (none or diagnostics): mails are sent without context";
  return mode;
}
smtp_client::context_mode context_of(const client::destination_container &target) {
  std::string problems;
  return context_of(target, problems);
}

// Whether a mail to `actual` goes where, and the way, the configured target
// says. `include context` is read from the configured target, and so must
// the place its diagnostics are sent to be: a request can carry a host entry
// for the target (a `recipient`, an `address`, `security = none`), and what
// it changed there would otherwise decide who reads the process names and
// log lines of this machine. Any key counts, not a list of the ones that
// route today: a mail that is not the configured target's goes without.
bool as_configured(const client::destination_container &actual, const client::destination_container &configured) {
  return actual.address.to_string() == configured.address.to_string() && actual.data == configured.data;
}
}  // namespace

// What the machine looked like at its latest failed check, for a mail about
// a result received at `received`: asked of the core when the mail is built,
// on the thread that builds it, and never kept for a mail that waits. False
// for none, whatever the reason - the mail goes out without.
bool SMTPClient::read_context(const std::time_t received, notification::context &out) {
  std::string why;
  try {
    const nscapi::core_wrapper *core = get_core();
    const smtp_client::failure_source source{[core](const unsigned long long since, const unsigned int limit) { return core->get_failures(since, limit); },
                                             [core](const unsigned long long index) { return core->get_failure_context(index); }};
    if (smtp_client::read_failure_context(source, received, out, why)) return true;
  } catch (const std::exception &e) {
    why = e.what();
  } catch (...) {
    why = "unknown error";
  }
  NSC_DEBUG_MSG("SMTP: the mail is sent without context: " + why);
  return false;
}

bool SMTPClient::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  std::wstring template_string, sender, recipient;
  // A result that arrives from here on waits for the settings this load
  // reads, however the load ends.
  {
    std::lock_guard<std::mutex> lock(notifiers_mutex_);
    loading_ = true;
    loading_thread_ = boost::this_thread::get_id();
  }
  struct when_done {
    SMTPClient &module;
    ~when_done() { module.loaded(); }
  } done{*this};
  // Entered again on the live module by a settings reload: whatever the
  // previous load started stops first, and a target's notifier is created
  // again by its next result, with the policy as it now reads.
  stop_notifiers();
  try {
    // Read into a state of its own and published once complete: the one in
    // use stays whole until then.
    const std::shared_ptr<settings_state> next = std::make_shared<settings_state>();
    client::configuration &config = next->client;
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias("SMTP", alias, "client");
    config.set_path(settings.alias().get_settings_path("targets"));

    // clang-format off
    settings.alias().add_path_to_settings()
      ("SMTP CLIENT SECTION", "Section for SMTP passive check module.")
      ("handlers", sh::fun_values_path([this, &config] (auto key, auto value) { this->add_command(config, key, value); }),
	      "CLIENT HANDLER SECTION", "",
	      "CLIENT HANDLER", "For more configuration options add a dedicated section")

      ("targets", sh::fun_values_path([this, &config] (auto key, auto value) { this->add_target(config, key, value); }),
	      "REMOTE TARGET DEFINITIONS", "",
	      "TARGET", "For more configuration options add a dedicated section")
      ;

    // clang-format on
    settings.alias()
        .add_key_to_settings()
        .add_string("hostname", sh::string_key(&hostname_, "auto"), "HOSTNAME",
                    "The host name of the monitored computer: the ${host} of a result that does not name a host of its own "
                    "(a schedule without source, a script's simple_submit), and the EHLO name when the target sets no ehlo-hostname.\n"
                    "Set this to auto (default) to use the windows name of the computer.\n\n"
                    "auto\tHostname\n"
                    "${host}\tHostname\n"
                    "${host_lc}\tHostname in lowercase\n"
                    "${host_uc}\tHostname in uppercase\n"
                    "${domain}\tDomainname\n"
                    "${domain_lc}\tDomainname in lowercase\n"
                    "${domain_uc}\tDomainname in uppercase\n"
                    "${address_ipv4}\tIPv4 address of the computer\n"
                    "${address_ipv6}\tIPv6 address of the computer (lowercase, compressed)\n"
                    "${address_ipv6_lc}\tIPv6 address in lowercase (compressed)\n"
                    "${address_ipv6_uc}\tIPv6 address in uppercase (compressed)\n"
                    "${address_ipv6_lc_comp}\tIPv6 address in lowercase, compressed (2001:db8::7)\n"
                    "${address_ipv6_lc_uncomp}\tIPv6 address in lowercase, uncompressed (2001:0db8:0000:0000:0000:0000:0000:0007)\n"
                    "${address_ipv6_uc_comp}\tIPv6 address in uppercase, compressed\n"
                    "${address_ipv6_uc_uncomp}\tIPv6 address in uppercase, uncompressed\n")

        .add_string("channel", sh::string_key(&channel_, "SMTP"), "CHANNEL", "The channel to listen to.");

    settings.register_all();
    settings.notify();

    // Resolve the trusted CA bundle once, the same way CheckNet and CheckNSCP
    // do. ${ca-path} expands to the distribution's own bundle on unix and to
    // the Windows ROOT store the service exports at boot; it is what a target
    // that does not name its own `ca` verifies against.
    next->handler->default_ca = get_core()->expand_path("${ca-path}");

    // Expanded from what notify() just stored, so a settings reload re-reads
    // the setting rather than expanding the previous result again. Handed to
    // the handler directly, not through configuration::set_sender(): see
    // smtp_client_handler::hostname for why.
    next->handler->set_hostname(socket_helpers::expand_hostname(hostname_));

    config.finalize(nscapi::settings_proxy::create(get_id(), get_core()));

    // Said once, at load, rather than on every result the policy is read for.
    // `default` is kept as a template rather than an object, so it is named.
    std::set<std::string> names{"default"};
    for (const std::string &name : config.targets.get_alias_list()) names.insert(name);
    std::map<std::string, client::notify::policy> beating;
    for (const std::string &name : names) {
      std::string problems;
      const client::destination_container target = config.get_target(name);
      const client::notify::policy rules = policy_of(target, problems);
      if (!problems.empty()) NSC_LOG_ERROR("SMTP target " + name + ": " + problems);
      std::string context_problems;
      context_of(target, context_problems);
      if (!context_problems.empty()) NSC_LOG_ERROR("SMTP target " + name + ": " + context_problems);
      // Keyed as handleNotification() keys the target's results.
      if (rules.heartbeat.count() > 0) beating[target.configured_target.empty() ? name : target.configured_target] = rules;
    }
    {
      std::lock_guard<std::mutex> lock(notifiers_mutex_);
      state_ = next;
      accepting_ = true;
    }
    // A target with a heartbeat starts its notifier now rather than on its
    // first result: the heartbeat is what says the agent is alive, and must
    // not wait for a schedule to report. Not for a module loaded only to run
    // a command (dontStart), which would start a thread for nothing.
    if (mode != NSCAPI::dontStart) {
      for (const auto &kv : beating) notifier_for(kv.first, kv.second, next);
    }

    nscapi::core_helper core(get_core(), get_id());
    core.register_channel(channel_);
  } catch (const nsclient::nsclient_exception &e) {
    NSC_LOG_ERROR_EXR("load", e);
    return false;
  } catch (std::exception &e) {
    NSC_LOG_ERROR_EXR("NSClient API exception: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("NSClient API exception: ");
    return false;
  }
  return true;
}

// The end of a load, however it went: the calls that waited for it go on,
// with the settings it published or, if it failed, the ones before it.
void SMTPClient::loaded() {
  {
    std::lock_guard<std::mutex> lock(notifiers_mutex_);
    loading_ = false;
    loading_thread_ = boost::thread::id();
  }
  loaded_.notify_all();
}

// The settings to handle a call with. During a load, what it is reading:
// the call waits for it rather than take the settings it is replacing, so a
// result that arrives mid-reload is handled as the new settings say.
std::shared_ptr<SMTPClient::settings_state> SMTPClient::settings() {
  std::unique_lock<std::mutex> lock(notifiers_mutex_);
  const boost::thread::id self = boost::this_thread::get_id();
  loaded_.wait(lock, [this, self] { return !loading_ || loading_thread_ == self; });
  return state_;
}

void SMTPClient::add_target(client::configuration &config, std::string key, std::string arg) {
  try {
    config.add_target(nscapi::settings_proxy::create(get_id(), get_core()), key, arg);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add target: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add target: " + key);
  }
}

void SMTPClient::add_command(client::configuration &config, std::string key, std::string arg) {
  try {
    nscapi::core_helper core(get_core(), get_id());
    const std::string k = config.add_command(key, arg);
    if (!k.empty()) core.register_command(k.c_str(), "SMTP relay for: " + key);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + key);
  }
}

/**
 * Unload (terminate) module.
 * Attempt to stop the background processing thread.
 * @return true if successfully, false if not (if not things might be bad)
 */
bool SMTPClient::unloadModule() {
  // The settings are kept: a reload unloads and then loads again, and a
  // call still running meanwhile goes on with them until the load publishes
  // new ones. They go with the module.
  stop_notifiers();
  return true;
}

// Closes every notifier, which saves its state for the last time; a mail in
// flight is waited for. Joined outside the lock, so a result arriving
// meanwhile is not held up behind a send. A result that got hold of one of
// these notifiers before the swap is refused by it once it is closed, and
// handleNotification() takes it to the notifier that replaces it; nothing
// that still holds a closed notifier writes its state again.
void SMTPClient::stop_notifiers() {
  std::map<std::string, std::shared_ptr<notifier_type> > stopping;
  {
    std::lock_guard<std::mutex> lock(notifiers_mutex_);
    accepting_ = false;
    stopping.swap(notifiers_);
  }
  for (const auto &kv : stopping) kv.second->close();
}

// `from` is the settings `rules` were read from. A notifier is only made from
// the published ones: one made from settings a reload has since replaced
// would go on with the old policy and target until the next reload.
std::shared_ptr<SMTPClient::notifier_type> SMTPClient::notifier_for(const std::string &target, const client::notify::policy &rules,
                                                                    const std::shared_ptr<settings_state> &from) {
  std::lock_guard<std::mutex> lock(notifiers_mutex_);
  if (!accepting_ || from != state_) return nullptr;
  const auto it = notifiers_.find(target);
  if (it != notifiers_.end()) return it->second;

  std::shared_ptr<client::notify::counters> &stats = counters_[target];
  if (!stats) stats = std::make_shared<client::notify::counters>();
  notifier_type::options opts;
  opts.name = "SMTP target " + target;
  opts.rules = rules;
  // What the target knows is kept in the core's storage, one entry a target:
  // read when the agent starts, written when it exits, and untouched by a
  // settings reload in between.
  opts.read_state = [this, target]() {
    const nscapi::core_helper::storage_map saved = nscapi::core_helper(get_core(), get_id()).get_storage_strings(state_context(), true);
    const auto found = saved.find(target);
    return found == saved.end() ? std::string() : found->second;
  };
  opts.write_state = [this, target](const std::string &state) {
    return nscapi::core_helper(get_core(), get_id()).put_storage(state_context(), target, state, true, false);
  };
  // What a `removed` mail needs after a restart, when the check's result is
  // gone: the result's names, status and the start of its output, and the
  // host it was about. The target and the sender are the configured ones.
  opts.keep = [](const notification_payload &p, const std::size_t most) { return smtp_client::keep_for_removal(p.result, p.sender.get_host(), most); };
  opts.restore = [from, target](const std::string &kept, notification_payload &out) {
    PB::Commands::QueryResponseMessage::Response result;
    std::string host;
    if (!smtp_client::restore_for_removal(kept, result, host)) return false;
    client::destination_container sender = from->client.get_sender();
    if (!host.empty()) sender.set_host(host);
    // No receive time: what the machine looks like now is not what it looked
    // like when this result arrived.
    out = notification_payload{result, sender, from->client.get_target(target), 0};
    return true;
  };
  const std::shared_ptr<smtp_client::smtp_client_handler> handler = from->handler;
  const bool with_context = context_of(from->client.get_target(target)) == smtp_client::context_mode::diagnostics;
  const auto n = std::make_shared<notifier_type>(
      opts,
      [this, from, handler, target, with_context](const notifier_type::message_type &m, std::string &error) {
        // About the target, not a result: it goes from the target as it is
        // configured, about this agent - in the settings this notifier was
        // made from, which a reload does not touch: it publishes new ones.
        if (m.what == client::notify::kind::heartbeat)
          return handler->send_notification(from->client.get_sender(), from->client.get_target(target), smtp_client::heartbeat_result(m.told), m.about, error);
        if (m.what == client::notify::kind::removed)
          return handler->send_notification(m.payload.sender, m.payload.target, smtp_client::removed_result(m.payload.result), m.about, error);
        // Read now, when the mail is built, rather than held with the result
        // for as long as the mail waits: a queue of mails is then a queue of
        // results, whatever the diagnostics weigh. A mail that is retried
        // reads it again, and gets none once the failure it belongs to is no
        // longer the newest by much.
        notification::context extra;
        const bool has_context = with_context && as_configured(m.payload.target, from->client.get_target(target)) &&
                                 smtp_client::wants_context(m.about.kind, m.payload.result.result()) && read_context(m.payload.received, extra);
        return handler->send_notification(m.payload.sender, m.payload.target, m.payload.result, m.about, error, has_context ? &extra : nullptr);
      },
      [](const client::notify::log_level level, const std::string &text) {
        if (level == client::notify::log_level::error) {
          NSC_LOG_ERROR(text);
        } else if (level == client::notify::log_level::warning) {
          NSC_LOG_WARNING(text);
        } else {
          NSC_DEBUG_MSG(text);
        }
      },
      stats);
  n->load(client::notify::clock_type::now());
  n->start(NSC_THREAD_REPORTER);
  notifiers_[target] = n;
  return n;
}

void SMTPClient::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  using nscapi::metrics::describe;
  using nscapi::metrics::metric;
  std::map<std::string, std::shared_ptr<client::notify::counters> > snapshot;
  {
    std::lock_guard<std::mutex> lock(notifiers_mutex_);
    snapshot = counters_;
  }
  // Only the targets that send changes have a queue to describe.
  if (snapshot.empty()) return;
  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("smtp");
  describe(bundle, "The mail queues of the SMTP targets that send only changes (notify = changes)");
  for (const auto &kv : snapshot) {
    const client::notify::counters &c = *kv.second;
    metric(bundle, "queued").instance(kv.first).label("target", kv.first).help("Mails waiting to be sent, or to be retried").gauge(c.queued.load());
    metric(bundle, "sent").instance(kv.first).label("target", kv.first).help("Mails the server took since the agent was started").counter(c.sent.load());
    metric(bundle, "failed")
        .instance(kv.first)
        .label("target", kv.first)
        .help("Attempts to send a mail that failed since the agent was started")
        .counter(c.failed.load());
    metric(bundle, "dropped")
        .instance(kv.first)
        .label("target", kv.first)
        .help("Mails dropped because too many were waiting, since the agent was started")
        .counter(c.dropped.load());
  }
}

void SMTPClient::query_fallback(const PB::Commands::QueryRequestMessage &request_message, PB::Commands::QueryResponseMessage &response_message) {
  settings()->client.do_query(request_message, response_message);
}

namespace {
// Whether a command line names the `test` verb: `nscp smtp test`, which
// arrives either as the command or as the first argument of an unnamed one.
// Everything else on the command line is a submission, as it always was.
bool is_test_verb(const PB::Commands::ExecuteRequestMessage::Request &request) {
  if (request.command() == "test") return true;
  return request.command().empty() && request.arguments_size() > 0 && request.arguments(0) == "test";
}
}  // namespace

bool SMTPClient::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response) {
  if (target_mode != NSCAPI::target_module) return false;
  if (request.payload_size() == 1 && is_test_verb(request.payload(0))) {
    send_test(request.payload(0), response.add_payload());
    return true;
  }
  return settings()->client.do_exec(request, response, "_submit");
}

// `nscp smtp test [--target name]`: one sample alert through a configured
// target, by the path a scheduled check's result takes - the target's own
// address, credentials, recipients and templates, and nothing from the
// command line that could stand in for them. It answers the question a new
// setup has: does a mail arrive, and what does it look like.
void SMTPClient::send_test(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  response->set_command("test");
  std::string target;
  po::options_description desc("Send a sample alert through a configured target, to see that mail arrives and what it looks like");
  // clang-format off
  desc.add_options()
    ("help", "Show this help.")
    ("target", po::value<std::string>(&target)->default_value("default"), "The target to send through: a section under the targets path.")
    ;
  // clang-format on
  std::vector<std::string> args(request.arguments().begin(), request.arguments().end());
  if (request.command().empty() && !args.empty()) args.erase(args.begin());
  try {
    po::variables_map vm;
    po::store(po::command_line_parser(args).options(desc).run(), vm);
    po::notify(vm);
    if (vm.count("help") != 0) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return;
    }
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, std::string(e.what()) + "\n" + nscapi::program_options::help(desc));
    return;
  }
  const std::shared_ptr<settings_state> current = settings();
  client::configuration &config = current->client;
  // get_target() answers an unknown name with the default target, which is
  // right for a submission and wrong here: the mail would arrive, from a
  // target other than the one being tested.
  if (!config.find_target(target)) {
    nscapi::protobuf::functions::set_response_bad(*response, "There is no target called '" + target + "'");
    return;
  }

  PB::Commands::SubmitRequestMessage submit;
  submit.mutable_header()->set_recipient_id(target);
  submit.add_payload()->CopyFrom(smtp_client::sample_result());
  PB::Commands::SubmitResponseMessage result;
  config.do_submit(submit, result);

  const client::destination_container d = config.get_target(target);
  const std::string where = d.get_string_data("recipient") + " through " + d.address.host + ":" + d.address.get_port_string("587");
  if (result.payload_size() == 0) {
    nscapi::protobuf::functions::set_response_bad(*response, "The test mail to " + where + " was not sent: the target produced no answer");
    return;
  }
  const auto &outcome = result.payload(0).result();
  if (outcome.code() == PB::Common::Result::STATUS_OK) {
    nscapi::protobuf::functions::set_response_good(*response, "Test mail sent to " + where);
  } else {
    nscapi::protobuf::functions::set_response_bad(*response, "The test mail to " + where + " was not sent: " + outcome.message());
  }
}

// A result on the channel. A target with `notify = all` (the default) sends
// it at once, exactly as before; one with `notify = changes` hands it to the
// target's notifier, which decides whether it is worth a mail and sends that
// from its own thread. The command line, REST and `nscp smtp test` do not come
// through here and always send at once, so they report what the server said.
void SMTPClient::handleNotification(const std::string &, const PB::Commands::SubmitRequestMessage &request_message,
                                    PB::Commands::SubmitResponseMessage *response_message) {
  const PB::Common::Header &header = request_message.header();
  // One set of settings for the whole result, however long its mails take.
  const std::shared_ptr<settings_state> current = settings();
  client::configuration &config = current->client;
  // The targets the request names, the way do_submit() reads them.
  std::string names = "default";
  if (!header.recipient_id().empty())
    names = header.recipient_id();
  else if (!header.destination_id().empty())
    names = header.destination_id();

  struct tracked_target {
    std::string name;
    std::string configured;
    client::notify::policy rules;
  };
  struct direct_target {
    std::string name;
    bool context;
  };
  std::vector<tracked_target> tracked;
  std::vector<direct_target> direct;
  bool direct_context = false;
  // A target is told about a result once, however many of the names resolve
  // to it: `default` twice, or a name that is not a target and so is the
  // default one. Counted twice, one result would confirm a problem alone.
  std::set<std::string> tracked_names;
  for (const std::string &t : str::utils::split_lst(names, std::string(","))) {
    const client::destination_container d = config.get_target(t);
    std::string problems;
    const client::notify::policy rules = policy_of(d, problems);
    if (rules.tracks()) {
      const std::string configured = d.configured_target.empty() ? t : d.configured_target;
      if (tracked_names.insert(configured).second) tracked.push_back(tracked_target{t, configured, rules});
    } else {
      // Asked for by the target, and for a mail the request left the
      // target's own: see as_configured().
      client::destination_container sent = d;
      sent.apply(t, header);
      const bool context = context_of(d) == smtp_client::context_mode::diagnostics && as_configured(sent, d);
      direct.push_back(direct_target{t, context});
      direct_context = direct_context || context;
    }
  }
  if (tracked.empty() && !direct_context) {
    config.do_submit(request_message, *response_message);
    return;
  }
  // When the result arrived: what the context of its mail is matched against.
  const std::time_t received = std::time(nullptr);
  {
    // The context is of the machine, so the targets that want it share one
    // read - made only when a result that is not OK is about to be mailed,
    // here, on the thread the mail is built on.
    bool any_problem = false;
    for (const PB::Commands::QueryResponseMessage::Response &p : request_message.payload())
      any_problem = any_problem || smtp_client::wants_context("result", p.result());
    notification::context extra;
    bool asked = false, has_context = false;
    for (const direct_target &t : direct) {
      PB::Commands::SubmitRequestMessage one = request_message;
      one.mutable_header()->set_recipient_id(t.name);
      if (t.context && any_problem && !asked) {
        asked = true;
        has_context = read_context(received, extra);
      }
      const smtp_client::channel_context_scope scope(t.context && has_context ? &extra : nullptr);
      config.do_submit(one, *response_message);
    }
  }
  for (const tracked_target &t : tracked) {
    const std::shared_ptr<notifier_type> n = notifier_for(t.configured, t.rules, current);
    client::destination_container d = config.get_target(t.name);
    d.apply(t.name, header);
    client::destination_container s = config.get_sender();
    s.apply_sender(header.sender_id(), header);
    for (const PB::Commands::QueryResponseMessage::Response &p : request_message.payload()) {
      const std::string alias = p.alias().empty() ? p.command() : p.alias();
      // What the notifier keeps state under. Two hosts reporting under the
      // same alias are two checks, not one flapping between them, so a result
      // that names the host it is from - in the payload, or as the request's
      // sender, which is where a relayed passive result (NSCA) and a
      // schedule's `source` put it - is keyed on both. One that names no host
      // (a local schedule without `source`) is keyed on the alias alone.
      const std::string &from = p.source().empty() ? header.sender_id() : p.source();
      const std::string key = from.empty() ? alias : alias + "@" + from;
      // A settings reload can close the notifier between the lookup and the
      // observe(); it then refuses the result. Not handed to the notifier
      // that replaced it: that one goes by the new settings, and this result
      // was read with the old ones.
      const bool taken =
          n && n->observe(key, client::notify::to_status(static_cast<int>(p.result())), notification_payload{smtp_client::held_result(p), s, d, received});
      if (!taken) {
        nscapi::protobuf::functions::append_simple_submit_response_payload(response_message->add_payload(), alias, false,
                                                                           "SMTPClient is reloading; the result was not tracked");
        continue;
      }
      nscapi::protobuf::functions::append_simple_submit_response_payload(response_message->add_payload(), alias, true,
                                                                         "Tracked by SMTP target " + t.configured);
    }
  }
}
