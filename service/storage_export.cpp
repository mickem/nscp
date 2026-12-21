// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_export.hpp"

#include <boost/json.hpp>
#include <bytes/base64.hpp>
#include <limits>
#include <str/utf8.hpp>

namespace nsclient {
namespace core {
namespace storage_export {

namespace {
namespace json = boost::json;

bool get_string(const json::object &o, const char *name, std::string &out, bool required, std::string &error) {
  const json::value *v = o.if_contains(name);
  if (v == nullptr) {
    if (required) error = std::string("\"") + name + "\" is missing";
    return !required;
  }
  if (!v->is_string()) {
    error = std::string("\"") + name + "\" is not a string";
    return false;
  }
  out = std::string(v->as_string().data(), v->as_string().size());
  return true;
}

bool get_bool(const json::object &o, const char *name, bool &out, std::string &error) {
  const json::value *v = o.if_contains(name);
  if (v == nullptr) return true;
  if (!v->is_bool()) {
    error = std::string("\"") + name + "\" is not true or false";
    return false;
  }
  out = v->as_bool();
  return true;
}

bool get_time(const json::object &o, const char *name, std::int64_t &out, std::string &error) {
  const json::value *v = o.if_contains(name);
  if (v == nullptr) return true;
  if (v->is_int64() && v->as_int64() >= 0) {
    out = v->as_int64();
    return true;
  }
  if (v->is_uint64() && v->as_uint64() <= static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
    out = static_cast<std::int64_t>(v->as_uint64());
    return true;
  }
  error = std::string("\"") + name + "\" is not a whole number of seconds (0 or more)";
  return false;
}

bool read_entry(const json::value &value, storage_record &r, std::string &error) {
  if (!value.is_object()) {
    error = "not an object";
    return false;
  }
  const json::object &o = value.as_object();
  std::string text;
  std::string encoding = "utf8";
  std::string lifetime = "persistent";
  std::string context;
  std::string key;
  bool binary = false;
  bool secret = false;
  std::int64_t ttl = 0;
  std::int64_t created = 0;
  std::int64_t written = 0;
  std::int64_t read = 0;
  if (!get_string(o, "plugin", r.plugin, true, error) || !get_string(o, "alias", r.alias, false, error) || !get_string(o, "context", context, true, error) ||
      !get_string(o, "key", key, true, error) || !get_string(o, "value", text, true, error) || !get_string(o, "value_encoding", encoding, false, error) ||
      !get_bool(o, "binary_data", binary, error) || !get_bool(o, "private_data", secret, error) || !get_string(o, "lifetime", lifetime, false, error) ||
      !get_time(o, "ttl_seconds", ttl, error) || !get_time(o, "created", created, error) || !get_time(o, "last_written", written, error) ||
      !get_time(o, "last_read", read, error)) {
    return false;
  }
  std::string bytes;
  if (encoding == "utf8") {
    bytes = text;
  } else if (encoding == "base64") {
    bytes = bytes::base64_decode(text);
    if (bytes.empty() && !text.empty()) {
      error = "\"value\" is not valid base64";
      return false;
    }
  } else {
    error = "\"value_encoding\" is " + encoding + ", not utf8 or base64";
    return false;
  }
  r.entry.set_context(context);
  r.entry.set_key(key);
  r.entry.set_value(bytes);
  r.entry.set_binary_data(binary);
  r.entry.set_private_data(secret);
  if (lifetime == "transient") {
    r.entry.set_lifetime(PB::Storage::Storage_Entry::TRANSIENT);
    r.entry.set_ttl_seconds(ttl);
  } else if (lifetime != "persistent") {
    error = "\"lifetime\" is " + lifetime + ", not persistent or transient";
    return false;
  }
  r.entry.set_created(created);
  r.entry.set_last_written(written);
  r.entry.set_last_read(read);
  r.entry.set_expires(storage_expires_at(r.entry));
  return true;
}
}  // namespace

bool value_is_text(const PB::Storage::Storage_Entry &entry) { return !entry.binary_data() && utf8::is_valid(entry.value()); }

std::string write(const record_list &records, const std::string &store, const std::int64_t exported_at) {
  // One entry per line: a backup someone may have to read, or diff.
  std::string out = "{\n";
  out += "  \"format\": " + json::serialize(json::value(format_name)) + ",\n";
  out += "  \"version\": " + json::serialize(json::value(format_version)) + ",\n";
  out += "  \"exported_at\": " + json::serialize(json::value(exported_at)) + ",\n";
  out += "  \"store\": " + json::serialize(json::value(store)) + ",\n";
  out += "  \"entries\": [";
  bool first = true;
  for (const storage_record &r : records) {
    const PB::Storage::Storage_Entry &e = r.entry;
    json::object o;
    o["plugin"] = r.plugin;
    o["alias"] = r.alias;
    o["context"] = e.context();
    o["key"] = e.key();
    if (value_is_text(e)) {
      o["value"] = e.value();
      o["value_encoding"] = "utf8";
    } else {
      o["value"] = bytes::base64_encode(e.value());
      o["value_encoding"] = "base64";
    }
    o["binary_data"] = e.binary_data();
    o["private_data"] = e.private_data();
    const bool transient = e.lifetime() == PB::Storage::Storage_Entry::TRANSIENT;
    o["lifetime"] = transient ? "transient" : "persistent";
    o["ttl_seconds"] = transient ? e.ttl_seconds() : static_cast<std::int64_t>(0);
    o["created"] = e.created();
    o["last_written"] = e.last_written();
    o["last_read"] = e.last_read();
    out += first ? "\n    " : ",\n    ";
    out += json::serialize(o);
    first = false;
  }
  out += first ? "]\n}\n" : "\n  ]\n}\n";
  return out;
}

bool read(const std::string &text, record_list &records, std::string &error) {
  json::value doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception &e) {
    error = std::string("not JSON: ") + e.what();
    return false;
  }
  if (!doc.is_object()) {
    error = "not an nscp storage export (not a JSON object)";
    return false;
  }
  const json::object &o = doc.as_object();
  const json::value *format = o.if_contains("format");
  if (format == nullptr || !format->is_string() || format->as_string() != format_name) {
    error = std::string("not an nscp storage export (\"format\" is not \"") + format_name + "\")";
    return false;
  }
  const json::value *version = o.if_contains("version");
  if (version == nullptr || !version->is_int64() || version->as_int64() < 1) {
    error = "\"version\" is missing or not a version number";
    return false;
  }
  if (version->as_int64() > format_version) {
    error = "written by a newer nscp (format version " + std::to_string(version->as_int64()) + ", this one reads up to " + std::to_string(format_version) + ")";
    return false;
  }
  const json::value *entries = o.if_contains("entries");
  if (entries == nullptr || !entries->is_array()) {
    error = "\"entries\" is missing or not a list";
    return false;
  }
  record_list read_records;
  std::size_t index = 0;
  for (const json::value &v : entries->as_array()) {
    storage_record r;
    std::string why;
    if (!read_entry(v, r, why)) {
      error = "entry " + std::to_string(index) + ": " + why;
      return false;
    }
    read_records.push_back(r);
    index++;
  }
  records.insert(records.end(), read_records.begin(), read_records.end());
  return true;
}

}  // namespace storage_export
}  // namespace core
}  // namespace nsclient
