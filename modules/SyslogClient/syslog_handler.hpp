// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <nscapi/settings/helper.hpp>

namespace syslog_handler {
namespace sh = nscapi::settings_helper;

struct syslog_target_object : public nscapi::targets::target_object {
  typedef nscapi::targets::target_object parent;

  syslog_target_object(std::string alias, std::string path) : parent(alias, path) {
    set_property_int("timeout", 30);
    set_property_string("path", "/nsclient++");
    set_property_string("severity", "error");
    set_property_string("facility", "kernel");
    // The property keys here (and in read() below) must be the data keys
    // connection_data reads - "tag template", "message template" and the
    // "<state> severity" family - or the configured value silently never
    // reaches the wire. The settings keys (tag_syntax/message_syntax) are
    // unchanged; only the internal property name is aligned.
    set_property_string("tag template", "NSCA");
    set_property_string("message template", "%message%");
    set_property_string("ok severity", "informational");
    set_property_string("warning severity", "warning");
    set_property_string("critical severity", "critical");
    set_property_string("unknown severity", "emergency");
  }
  syslog_target_object(const nscapi::settings_objects::object_instance other, std::string alias, std::string path) : parent(other, alias, path) {}

  virtual void read(nscapi::settings_helper::settings_impl_interface_ptr proxy, bool oneliner, bool is_sample) {
    parent::read(proxy, oneliner, is_sample);

    nscapi::settings_helper::settings_registry settings(proxy);

    nscapi::settings_helper::path_extension root_path = settings.path(get_path());
    if (is_sample) root_path.set_sample();

    root_path.add_key()
        .add_string("severity", sh::string_fun_key([this](auto value) { this->set_property_string("severity", value); }, "error"), "TODO", "")
        .add_string("facility", sh::string_fun_key([this](auto value) { this->set_property_string("facility", value); }, "kernel"), "TODO", "")
        .add_string("tag_syntax", sh::string_fun_key([this](auto value) { this->set_property_string("tag template", value); }, "NSCA"), "TAG TEMPLATE",
                    "The TAG field of the record, normally a fixed program name. Takes the same ${name} placeholders as `message_syntax`.")
        .add_string("message_syntax", sh::string_fun_key([this](auto value) { this->set_property_string("message template", value); }, "%message%"),
                    "MESSAGE TEMPLATE",
                    "The text of the record. ${name} (or %(name), or the older %name%) is replaced with a field of the result: host, alias (the "
                    "schedule's name, or the command), command, status (OK, WARNING, CRITICAL, UNKNOWN), output (the check's text without performance "
                    "data), perfdata, and message (both, as the Nagios plugin string).")
        .add_string("ok severity", sh::string_fun_key([this](auto value) { this->set_property_string("ok severity", value); }, "informational"), "TODO", "")
        .add_string("warning severity", sh::string_fun_key([this](auto value) { this->set_property_string("warning severity", value); }, "warning"), "TODO", "")
        .add_string("critical severity", sh::string_fun_key([this](auto value) { this->set_property_string("critical severity", value); }, "critical"), "TODO",
                    "")
        .add_string("unknown severity", sh::string_fun_key([this](auto value) { this->set_property_string("unknown severity", value); }, "emergency"), "TODO",
                    "");

    settings.register_all();
    settings.notify();
  }
};

struct options_reader_impl : public client::options_reader_interface {
  virtual nscapi::settings_objects::object_instance create(std::string alias, std::string path) { return std::make_shared<syslog_target_object>(alias, path); }
  virtual nscapi::settings_objects::object_instance clone(nscapi::settings_objects::object_instance parent, const std::string alias, const std::string path) {
    return std::make_shared<syslog_target_object>(parent, alias, path);
  }

  void process(boost::program_options::options_description &desc, client::destination_container &source, client::destination_container &data) {
    // clang-format off
  desc.add_options()
    ("path", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("path", value); }),
    "")
    ("severity,s", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("severity", value); }),
    "Severity of error message")
    // The data keys must match what connection_data reads ("<state> severity",
    // with a space): the underscore variants used to be stored here and were
    // never read, so these options silently did nothing.
    ("unknown-severity", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("unknown severity", value); }),
    "Severity to use when the check result is UNKNOWN")
    ("ok-severity", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("ok severity", value); }),
    "Severity to use when the check result is OK")
    ("warning-severity", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("warning severity", value); }),
    "Severity to use when the check result is WARNING")
    ("critical-severity", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("critical severity", value); }),
    "Severity to use when the check result is CRITICAL")
    ("facility,f", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("facility", value); }),
    "Facility of error message")
    ("tag template", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("tag template", value); }),
    "Tag template (TODO)")
    ("message template", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("message template", value); }),
    "Message template (TODO)")
    ;
    // clang-format on
  }
};
}  // namespace syslog_handler
