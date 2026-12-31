// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "storage_cli.hpp"

#include <algorithm>
#include <boost/filesystem.hpp>
#include <boost/json.hpp>
#include <bytes/base64.hpp>
#include <ctime>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <str/rfc3339.hpp>
#include <str/utf8.hpp>
#include <utility>

#include "storage_export.hpp"
#include "storage_file_backend.hpp"
#ifdef NSCP_HAVE_SQLITE
#include "storage_sqlite_backend.hpp"
#endif
#ifndef WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace po = boost::program_options;

namespace nsclient {
namespace core {
namespace storage_cli {

namespace {
namespace json = boost::json;
typedef storage_admin_result::code_type admin_code;

// Which options each verb takes, besides the common ones.
const char *const kSelection[] = {"plugin", "alias", "context", "key", "unresolved", "legacy"};
const std::map<std::string, std::set<std::string>> &verb_options() {
  static const std::map<std::string, std::set<std::string>> verbs = [] {
    std::map<std::string, std::set<std::string>> v;
    const std::set<std::string> selection(std::begin(kSelection), std::end(kSelection));
    auto with = [&selection](std::initializer_list<const char *> extra) {
      std::set<std::string> s = selection;
      for (const char *e : extra) s.insert(e);
      return s;
    };
    v["list"] = with({"json", "values", "show-private", "expired", "entries"});
    v["export"] = with({"file", "force"});
    v["import"] = with({"file", "create", "overwrite", "dry-run", "to-plugin", "to-alias", "json"});
    v["delete"] = with({"all", "dry-run", "json"});
    v["rename"] = with({"to-plugin", "to-alias", "to-context", "to-key", "merge", "overwrite", "dry-run", "json"});
    v["prune"] = std::set<std::string>{"dry-run", "json"};
    v["help"] = std::set<std::string>();
    for (auto &verb : v) {
      if (verb.first != "help") verb.second.insert("database");
    }
    return v;
  }();
  return verbs;
}

std::string plural(std::size_t n, const std::string &one, const std::string &many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
std::string entries_word(std::size_t n) { return plural(n, "entry", "entries"); }

std::string utc(std::int64_t t, const char *unset) { return t > 0 ? str::format_rfc3339(t) : std::string(unset); }

// Text a terminal can show as it is: valid UTF-8, not marked binary, and no
// control characters but a tab.
bool printable(const PB::Storage::Storage_Entry &e) {
  if (!storage_export::value_is_text(e)) return false;
  for (const char c : e.value()) {
    const unsigned char u = static_cast<unsigned char>(c);
    if ((u < 0x20 && u != '\t') || u == 0x7f) return false;
  }
  return true;
}

std::string text_value(const PB::Storage::Storage_Entry &e, bool show_private) {
  if (e.private_data() && !show_private) return "<private: --show-private prints it>";
  if (printable(e)) return e.value();
  return "base64:" + bytes::base64_encode(e.value());
}

std::string owner_label(const storage_admin &store, const storage_record &r) { return describe_owner(r.plugin, r.alias, store.owners_by_name()); }

void print_table(std::ostream &out, const std::vector<std::string> &header, const std::vector<std::vector<std::string>> &rows,
                 const std::vector<std::string> &trailers = std::vector<std::string>()) {
  std::vector<std::size_t> widths(header.size(), 0);
  for (std::size_t i = 0; i < header.size(); i++) widths[i] = header[i].size();
  for (const std::vector<std::string> &row : rows) {
    for (std::size_t i = 0; i < row.size() && i < widths.size(); i++) widths[i] = (std::max)(widths[i], row[i].size());
  }
  auto line = [&](const std::vector<std::string> &cells) {
    std::string s;
    for (std::size_t i = 0; i < cells.size(); i++) {
      s += cells[i];
      if (i + 1 < cells.size()) s += std::string(widths[i] - cells[i].size() + 2, ' ');
    }
    out << s << "\n";
  };
  line(header);
  for (std::size_t r = 0; r < rows.size(); r++) {
    line(rows[r]);
    if (r < trailers.size() && !trailers[r].empty()) out << trailers[r] << "\n";
  }
}

json::value time_json(const storage_admin &store, std::int64_t t) {
  if (!store.records_metadata()) return nullptr;
  return t;
}
json::value utc_json(const storage_admin &store, std::int64_t t) {
  if (!store.records_metadata()) return nullptr;
  return json::value(t > 0 ? str::format_rfc3339(t) : std::string());
}

json::object entry_json(const storage_admin &store, const storage_record &r, const options &opts) {
  const PB::Storage::Storage_Entry &e = r.entry;
  json::object o;
  o["plugin"] = r.plugin;
  o["alias"] = r.alias;
  o["owner"] = owner_label(store, r);
  o["context"] = e.context();
  o["key"] = e.key();
  o["size"] = static_cast<std::uint64_t>(e.value().size());
  o["binary_data"] = e.binary_data();
  o["private_data"] = e.private_data();
  const bool transient = e.lifetime() == PB::Storage::Storage_Entry::TRANSIENT;
  if (store.records_metadata()) {
    o["lifetime"] = transient ? "transient" : "persistent";
    o["ttl_seconds"] = transient ? e.ttl_seconds() : static_cast<std::int64_t>(0);
  } else {
    o["lifetime"] = nullptr;
    o["ttl_seconds"] = nullptr;
  }
  o["created"] = time_json(store, e.created());
  o["last_written"] = time_json(store, e.last_written());
  o["last_read"] = time_json(store, e.last_read());
  o["expires"] = time_json(store, transient ? e.expires() : 0);
  o["created_utc"] = utc_json(store, e.created());
  o["last_written_utc"] = utc_json(store, e.last_written());
  o["last_read_utc"] = utc_json(store, e.last_read());
  o["expires_utc"] = utc_json(store, transient ? e.expires() : 0);
  if (opts.expired) o["expired"] = r.expired;
  if (opts.values) {
    if (e.private_data() && !opts.show_private) {
      o["value"] = nullptr;
      o["value_withheld"] = true;
    } else if (storage_export::value_is_text(e)) {
      o["value"] = e.value();
      o["value_encoding"] = "utf8";
    } else {
      o["value"] = bytes::base64_encode(e.value());
      o["value_encoding"] = "base64";
    }
  }
  return o;
}

// What a failed operation exits with, after saying why.
int failure(const storage_admin_result &result, const options &opts, std::ostream &err) {
  switch (result.code) {
    case admin_code::busy:
      err << "Storage is busy: " << result.message << std::endl;
      return exit_busy;
    case admin_code::refused:
      err << "Refused: " << result.message << std::endl;
      return exit_refused;
    case admin_code::nothing_stored:
      err << "Not found: " << result.message << "." << std::endl;
      if (opts.verb == "import") {
        err << "Nothing was imported. --create starts a new store there." << std::endl;
      } else if (!opts.database) {
        err << "If it is elsewhere, name it with --database." << std::endl;
      }
      return exit_not_found;
    case admin_code::ok:
      return exit_ok;
    case admin_code::failed:
    default:
      err << "Storage error: " << result.message << std::endl;
      return exit_failed;
  }
}

void warn(const storage_admin_result &result, std::ostream &err) {
  if (result.ok() && !result.message.empty()) err << "Warning: " << result.message << std::endl;
}

void warn_agent_running(const storage_admin &store, const options &opts, std::ostream &err) {
  if (store.writes_through() || opts.dry_run) return;
  err << "Warning: this build keeps the store in " << store.location()
      << ", which a running agent holds in memory and writes back at shutdown. Stop the agent before changing it, or the change is lost when it stops."
      << std::endl;
}

void print_conflicts(const std::vector<std::string> &conflicts, std::ostream &err) {
  for (const std::string &c : conflicts) err << "  already stored: " << c << std::endl;
}

json::array conflicts_json(const std::vector<std::string> &conflicts) {
  json::array a;
  for (const std::string &c : conflicts) a.emplace_back(c);
  return a;
}

// ----- list ------------------------------------------------------------------

int do_list(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err) {
  record_list records;
  const storage_admin_result result = store.admin_list(opts.selection, opts.expired, records);
  if (!result.ok()) return failure(result, opts, err);
  warn(result, err);
  // Which file this is about, always: there can be several (another layout,
  // a copy), and what is not in the listing may be in one of those.
  if (!opts.json) {
    boost::system::error_code ec;
    const bool missing = boost::filesystem::status(store.location(), ec).type() == boost::filesystem::file_not_found;
    out << "# Store: " << store.location() << (missing ? " (not created yet)" : "") << std::endl;
  }

  const bool by_name = store.owners_by_name();
  if (opts.entries || opts.selection.context || opts.selection.key) {
    if (opts.json) {
      json::array a;
      for (const storage_record &r : records) a.push_back(entry_json(store, r, opts));
      out << json::serialize(a) << std::endl;
      return exit_ok;
    }
    if (!store.records_metadata()) out << "# " << store.location() << " records no lifetime and no times: every entry is kept for good." << std::endl;
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> trailers;
    for (const storage_record &r : records) {
      const PB::Storage::Storage_Entry &e = r.entry;
      std::string flags;
      if (e.binary_data()) flags = "binary";
      if (e.private_data()) flags += flags.empty() ? "private" : ",private";
      if (flags.empty()) flags = "-";
      const bool transient = e.lifetime() == PB::Storage::Storage_Entry::TRANSIENT;
      std::vector<std::string> row{owner_label(store, r), e.context(), e.key(), std::to_string(e.value().size()), flags};
      if (store.records_metadata()) {
        row.push_back(transient ? "transient (ttl " + std::to_string(e.ttl_seconds()) + "s)" : "persistent");
        row.push_back(utc(e.created(), "-"));
        row.push_back(utc(e.last_written(), "-"));
        row.push_back(utc(e.last_read(), "never"));
        row.push_back(transient ? utc(e.expires(), "-") + (r.expired ? " (expired)" : "") : "never");
      } else {
        for (int i = 0; i < 5; i++) row.push_back("not recorded");
      }
      rows.push_back(row);
      trailers.push_back(opts.values ? "    value: " + text_value(e, opts.show_private) : std::string());
    }
    print_table(out, {"OWNER", "CONTEXT", "KEY", "SIZE", "FLAGS", "LIFETIME", "CREATED", "LAST WRITTEN", "LAST READ", "EXPIRES"}, rows, trailers);
    return exit_ok;
  }

  // Owners, or with an owner named, its contexts.
  const bool contexts = opts.selection.has_owner();
  struct summary {
    std::string plugin;
    std::string alias;
    std::string context;
    std::set<std::string> contexts;
    std::size_t entries = 0;
    std::size_t size = 0;
  };
  std::vector<summary> rows;
  for (const storage_record &r : records) {
    if (rows.empty() || rows.back().plugin != r.plugin || rows.back().alias != r.alias || (contexts && rows.back().context != r.entry.context())) {
      summary s;
      s.plugin = r.plugin;
      s.alias = r.alias;
      if (contexts) s.context = r.entry.context();
      rows.push_back(s);
    }
    rows.back().contexts.insert(r.entry.context());
    rows.back().entries++;
    rows.back().size += r.entry.value().size();
  }
  if (opts.json) {
    json::array a;
    for (const summary &s : rows) {
      json::object o;
      o["plugin"] = s.plugin;
      o["alias"] = s.alias;
      o["owner"] = describe_owner(s.plugin, s.alias, by_name);
      if (contexts) {
        o["context"] = s.context;
      } else {
        o["contexts"] = static_cast<std::uint64_t>(s.contexts.size());
      }
      o["entries"] = static_cast<std::uint64_t>(s.entries);
      o["size"] = static_cast<std::uint64_t>(s.size);
      a.push_back(o);
    }
    out << json::serialize(a) << std::endl;
    return exit_ok;
  }
  if (rows.empty()) {
    out << "Nothing is stored under that selection." << std::endl;
    return exit_ok;
  }
  std::vector<std::vector<std::string>> table;
  for (const summary &s : rows) {
    if (contexts) {
      table.push_back({describe_owner(s.plugin, s.alias, by_name), s.context, std::to_string(s.entries), std::to_string(s.size)});
    } else {
      table.push_back({describe_owner(s.plugin, s.alias, by_name), std::to_string(s.contexts.size()), std::to_string(s.entries), std::to_string(s.size)});
    }
  }
  if (contexts) {
    print_table(out, {"OWNER", "CONTEXT", "ENTRIES", "SIZE"}, table);
  } else {
    print_table(out, {"OWNER", "CONTEXTS", "ENTRIES", "SIZE"}, table);
  }
  return exit_ok;
}

// ----- export ----------------------------------------------------------------

// Written for the account running the command only: an export holds private
// values (web sessions, script secrets).
bool write_private_file(const std::string &file, const std::string &data, bool force, bool &exists, std::string &error) {
  exists = false;
#ifndef WIN32
  int flags = O_WRONLY | O_CREAT | (force ? O_TRUNC : O_EXCL);
#ifdef O_NOFOLLOW
  flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
  flags |= O_CLOEXEC;
#endif
  const int fd = ::open(file.c_str(), flags, 0600);
  if (fd < 0) {
    exists = errno == EEXIST;
    error = std::strerror(errno);
    return false;
  }
  // An existing file (--force) keeps its mode through O_TRUNC.
  if (::fchmod(fd, 0600) != 0) {
    error = std::strerror(errno);
    ::close(fd);
    return false;
  }
  std::size_t written = 0;
  while (written < data.size()) {
    const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
    if (n < 0) {
      if (errno == EINTR) continue;
      error = std::strerror(errno);
      ::close(fd);
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  if (::close(fd) != 0) {
    error = std::strerror(errno);
    return false;
  }
  return true;
#else
  // On Windows the file inherits the folder's permissions.
  boost::system::error_code ec;
  if (!force && boost::filesystem::exists(file, ec)) {
    exists = true;
    error = "it exists";
    return false;
  }
  std::ofstream f(file.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
  if (!f.is_open()) {
    error = "could not be opened for writing";
    return false;
  }
  f.write(data.data(), static_cast<std::streamsize>(data.size()));
  f.close();
  if (f.fail()) {
    error = "could not be written";
    return false;
  }
  return true;
#endif
}

int do_export(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err) {
  record_list records;
  const storage_admin_result result = store.admin_list(opts.selection, false, records);
  if (!result.ok()) return failure(result, opts, err);
  warn(result, err);
  const std::string data = storage_export::write(records, store.kind(), static_cast<std::int64_t>(std::time(nullptr)));
  if (!opts.file || opts.file.value() == "-") {
    out << data << std::flush;
    err << "Exported " << entries_word(records.size()) << " (private values included)." << std::endl;
    return exit_ok;
  }
  bool exists = false;
  std::string error;
  if (!write_private_file(opts.file.value(), data, opts.force, exists, error)) {
    if (exists) {
      err << "Refused: " << opts.file.value() << " exists; --force overwrites it." << std::endl;
      return exit_refused;
    }
    err << "Could not write " << opts.file.value() << ": " << error << std::endl;
    return exit_failed;
  }
  err << "Exported " << entries_word(records.size()) << " to " << opts.file.value()
      << ". It holds private values (sessions, secrets): keep it as safe as the data directory." << std::endl;
  return exit_ok;
}

// ----- import ----------------------------------------------------------------

int do_import(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err, std::istream &in) {
  std::string text;
  if (!opts.file || opts.file.value() == "-") {
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  } else {
    std::ifstream f(opts.file.value().c_str(), std::ios::in | std::ios::binary);
    if (!f.is_open()) {
      err << "Could not read " << opts.file.value() << std::endl;
      return exit_failed;
    }
    text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  record_list all;
  std::string error;
  if (!storage_export::read(text, all, error)) {
    err << "Could not import " << (opts.file ? opts.file.value() : std::string("standard input")) << ": " << error << std::endl;
    return exit_failed;
  }
  // The selection picks records out of the file, by the owners it names.
  record_list records;
  for (const storage_record &r : all) {
    if (opts.selection.matches(r.plugin, r.alias, r.entry.context(), r.entry.key(), false)) records.push_back(r);
  }
  if (opts.to_plugin || opts.to_alias) {
    for (const storage_record &r : records) {
      if (r.plugin != records.front().plugin || r.alias != records.front().alias) {
        err << "Refused: --to-plugin and --to-alias import the entries of one owner under another, and the file (or the selection) holds several: "
            << describe_owner(records.front().plugin, records.front().alias, false) << ", " << describe_owner(r.plugin, r.alias, false)
            << ", ... Select one with --plugin and --alias." << std::endl;
        return exit_refused;
      }
    }
    for (storage_record &r : records) {
      if (store.owners_by_name()) {
        // One name per owner (the alias, or the module when there is none),
        // as a rename in this store works it out: what is given is the name.
        r.plugin = opts.to_plugin.get_value_or("");
        r.alias = opts.to_alias.get_value_or("");
      } else {
        if (opts.to_plugin) r.plugin = opts.to_plugin.value();
        if (opts.to_alias) r.alias = opts.to_alias.value();
      }
    }
    if (store.owners_by_name() && !records.empty() && records.front().plugin.empty() && records.front().alias.empty()) {
      err << "Refused: this store knows an owner by one name (the alias, or the module when there is none): with --to-alias \"\" give the module as "
             "--to-plugin."
          << std::endl;
      return exit_refused;
    }
  }
  warn_agent_running(store, opts, err);
  storage_change_report report;
  const storage_admin_result result =
      store.admin_import(records, opts.overwrite ? conflict_policy::replace_target : conflict_policy::keep_target, opts.create, opts.dry_run, report);
  if (!result.ok()) {
    print_conflicts(report.conflicts, err);
    return failure(result, opts, err);
  }
  warn(result, err);
  if (opts.json) {
    json::object o;
    o["verb"] = "import";
    o["database"] = store.location();
    o["dry_run"] = opts.dry_run;
    o["imported"] = static_cast<std::uint64_t>(report.changed);
    o["replaced"] = static_cast<std::uint64_t>(report.replaced);
    o["kept"] = static_cast<std::uint64_t>(report.kept);
    o["expired"] = static_cast<std::uint64_t>(report.expired);
    o["conflicts"] = conflicts_json(report.conflicts);
    out << json::serialize(o) << std::endl;
    return exit_ok;
  }
  out << (opts.dry_run ? "Would import " : "Imported ") << entries_word(report.changed) << " into " << store.location();
  if (report.replaced > 0) out << ", replacing " << entries_word(report.replaced) << " already stored";
  out << "." << std::endl;
  if (report.kept > 0) {
    out << plural(report.kept, "entry was", "entries were") << " already stored and " << (opts.dry_run ? "would be " : "")
        << "kept (--overwrite replaces them)." << std::endl;
    if (opts.dry_run) {
      for (const std::string &c : report.conflicts) out << "  kept: " << c << std::endl;
    }
  }
  if (report.expired > 0)
    out << plural(report.expired, "entry had", "entries had") << " expired and " << (opts.dry_run ? "would not be" : "was not") << " imported." << std::endl;
  return exit_ok;
}

// ----- delete ----------------------------------------------------------------

int do_delete(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err) {
  if (opts.selection.empty() && !opts.all) {
    err << "Refused: that would delete everything stored. Name what to delete (--plugin, --alias, --context, --key, --unresolved, --legacy), or pass --all."
        << std::endl;
    return exit_refused;
  }
  warn_agent_running(store, opts, err);
  storage_change_report report;
  const storage_admin_result result = store.admin_delete(opts.selection, opts.dry_run, report);
  if (!result.ok()) return failure(result, opts, err);
  warn(result, err);
  if (opts.json) {
    json::object o;
    o["verb"] = "delete";
    o["database"] = store.location();
    o["dry_run"] = opts.dry_run;
    o["deleted"] = static_cast<std::uint64_t>(report.changed);
    o["expired"] = static_cast<std::uint64_t>(report.expired);
    o["owners_removed"] = static_cast<std::uint64_t>(report.owners_removed);
    out << json::serialize(o) << std::endl;
    return exit_ok;
  }
  out << (opts.dry_run ? "Would delete " : "Deleted ") << entries_word(report.changed);
  if (report.expired > 0) out << " (and " << report.expired << " that had expired already)";
  if (report.owners_removed > 0)
    out << "; " << plural(report.owners_removed, "owner", "owners") << " left with nothing " << (opts.dry_run ? "would be removed" : "removed");
  out << "." << std::endl;
  return exit_ok;
}

// ----- rename ----------------------------------------------------------------

int do_rename(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err) {
  storage_move request;
  request.from = opts.selection;
  request.to_plugin = opts.to_plugin;
  request.to_alias = opts.to_alias;
  request.to_context = opts.to_context;
  request.to_key = opts.to_key;
  request.on_conflict = opts.merge ? conflict_policy::keep_target : opts.overwrite ? conflict_policy::replace_target : conflict_policy::refuse;
  warn_agent_running(store, opts, err);
  storage_change_report report;
  const storage_admin_result result = store.admin_move(request, opts.dry_run, report);
  if (!result.ok()) {
    print_conflicts(report.conflicts, err);
    return failure(result, opts, err);
  }
  warn(result, err);
  if (opts.json) {
    json::object o;
    o["verb"] = "rename";
    o["database"] = store.location();
    o["dry_run"] = opts.dry_run;
    o["moved"] = static_cast<std::uint64_t>(report.changed);
    o["replaced"] = static_cast<std::uint64_t>(report.replaced);
    o["kept"] = static_cast<std::uint64_t>(report.kept);
    o["expired"] = static_cast<std::uint64_t>(report.expired);
    o["owners_removed"] = static_cast<std::uint64_t>(report.owners_removed);
    o["conflicts"] = conflicts_json(report.conflicts);
    out << json::serialize(o) << std::endl;
    return exit_ok;
  }
  out << (opts.dry_run ? "Would move " : "Moved ") << entries_word(report.changed);
  if (report.replaced > 0) out << ", replacing " << entries_word(report.replaced) << " the target had";
  out << "." << std::endl;
  if (report.kept > 0) {
    out << plural(report.kept, "entry", "entries") << " the target already had " << (opts.dry_run ? "would be" : "were") << " kept, and the one"
        << (report.kept == 1 ? "" : "s") << " moved onto " << (report.kept == 1 ? "it" : "them") << " dropped (--merge)." << std::endl;
    for (const std::string &c : report.conflicts) out << "  kept: " << c << std::endl;
  }
  return exit_ok;
}

// ----- prune -----------------------------------------------------------------

int do_prune(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err) {
  storage_change_report report;
  const storage_admin_result result = store.admin_prune(opts.dry_run, report);
  if (!result.ok()) return failure(result, opts, err);
  if (result.ok() && !result.message.empty()) err << result.message << std::endl;
  if (opts.json) {
    json::object o;
    o["verb"] = "prune";
    o["database"] = store.location();
    o["dry_run"] = opts.dry_run;
    o["pruned"] = static_cast<std::uint64_t>(report.changed);
    o["owners_removed"] = static_cast<std::uint64_t>(report.owners_removed);
    out << json::serialize(o) << std::endl;
    return exit_ok;
  }
  if (!store.records_metadata()) return exit_ok;
  out << (opts.dry_run ? "Would delete " : "Deleted ") << plural(report.changed, "expired entry", "expired entries") << "." << std::endl;
  return exit_ok;
}

boost::optional<std::string> optional_string(const po::variables_map &vm, const char *name) {
  if (vm.count(name) == 0) return boost::none;
  return vm[name].as<std::string>();
}
}  // namespace

po::options_description describe_options() {
  po::options_description desc("Storage options");
  // clang-format off
  desc.add_options()
    ("database", po::value<std::string>(), "The database to work on, a copy or one from another installation, instead of the agent's own. It must exist, unless import --create.")
    ("plugin", po::value<std::string>(), "Select the entries of this module (its name, e.g. WEBServer). --plugin \"\" (or --unresolved) selects owners no module has adopted yet.")
    ("alias", po::value<std::string>(), "Select the entries of the instance loaded under this alias. --alias \"\" selects instances loaded without one.")
    ("context", po::value<std::string>(), "Select the entries of this context.")
    ("key", po::value<std::string>(), "Select the entry under this key.")
    ("unresolved", "Select the owners imported from an older agent's nsclient.db that no module has adopted yet (the same as --plugin \"\").")
    ("legacy", "Select the pre-upgrade entries of a version 1 nsclient.db that no module has claimed yet (the same as --plugin \"\" --alias \"\").")
    ("entries", "list: show the entries themselves, whatever the selection.")
    ("values", "list: show the values. A private value (a web session) is still withheld.")
    ("show-private", "list: with --values, show private values too.")
    ("expired", "list: include, and mark, transient entries that have expired but are not deleted yet.")
    ("json", "Print the answer as JSON (list, and the report of the other verbs).")
    ("file", po::value<std::string>(), "export: the file to write (owner-only on Unix; refused if it exists unless --force). "
                                       "import: the file to read. Standard output or input when not given, or given as -.")
    ("create", "import: start a new store when there is none. Without it that is an error.")
    ("force", "export: overwrite the file given with --file.")
    ("all", "delete: allow deleting everything when nothing is selected.")
    ("dry-run", "Say what would change, and change nothing.")
    ("overwrite", "import: replace entries that are already stored (by default they are kept). rename: replace the target's entries on a conflict.")
    ("merge", "rename: on a conflict keep the target's entry and drop the one being moved.")
    ("to-plugin", po::value<std::string>(), "rename, import: the module to move the entries to.")
    ("to-alias", po::value<std::string>(), "rename, import: the alias to move the entries to (\"\" for none).")
    ("to-context", po::value<std::string>(), "rename: the context to move the entries to (needs --context).")
    ("to-key", po::value<std::string>(), "rename: the key to move the entry to (needs --context and --key).")
  ;
  // clang-format on
  return desc;
}

std::string usage() {
  return "Usage: nscp storage <verb> [options]\n"
         "  Works on what modules keep in the core's store (${storage-path}/nsclient.sqlite3, or ${data-path}/nsclient.db in a build\n"
         "  without SQLite), found the way the agent finds it; --database names another file.\n"
         "  Verbs:\n"
         "    list     Owners, their contexts, or entries, depending on how much is selected. Never counts as a read.\n"
         "    export   Write the selected entries to a JSON file (or standard output), private values included.\n"
         "    import   Read such a file back. Entries already stored are kept unless --overwrite.\n"
         "             --create starts a store where there is none.\n"
         "    delete   Delete the selected entries (--all to delete everything).\n"
         "    rename   Move the selected owner's entries to another alias or module (--to-alias, --to-plugin),\n"
         "             or a context or key to another name (--to-context, --to-key).\n"
         "    prune    Delete the transient entries that have expired.\n"
         "  Select with --plugin, --alias, --context, --key, --unresolved and --legacy.\n"
         "  Exit codes: 0 done, 1 error, 2 bad arguments, 3 refused (nothing changed), 4 store busy (nothing changed),\n"
         "              5 no store found (nothing created).\n";
}

bool is_verb(const std::string &verb) { return verb_options().count(verb) == 1; }

bool read_options(const std::string &verb, const po::variables_map &vm, options &out, std::string &error) {
  const auto found = verb_options().find(verb);
  if (found == verb_options().end()) {
    error = verb.empty() ? "say what to do: list, export, import, delete, rename or prune" : "unknown verb: " + verb;
    return false;
  }
  out.verb = verb;
  const po::options_description all = describe_options();
  for (const boost::shared_ptr<po::option_description> &option : all.options()) {
    const std::string name = option->long_name();
    if (vm.count(name) && found->second.count(name) == 0) {
      error = "--" + name + " does not apply to " + verb;
      return false;
    }
  }
  out.selection.plugin = optional_string(vm, "plugin");
  out.selection.alias = optional_string(vm, "alias");
  out.selection.context = optional_string(vm, "context");
  out.selection.key = optional_string(vm, "key");
  if (vm.count("unresolved")) {
    if (out.selection.plugin) {
      error = "--unresolved and --plugin cannot both be given";
      return false;
    }
    out.selection.plugin = std::string();
  }
  if (vm.count("legacy")) {
    if (out.selection.plugin || out.selection.alias) {
      error = "--legacy cannot be given with --plugin, --alias or --unresolved";
      return false;
    }
    out.selection.plugin = std::string();
    out.selection.alias = std::string();
  }
  out.all = vm.count("all") != 0;
  out.dry_run = vm.count("dry-run") != 0;
  out.json = vm.count("json") != 0;
  out.values = vm.count("values") != 0;
  out.show_private = vm.count("show-private") != 0;
  out.expired = vm.count("expired") != 0;
  out.entries = vm.count("entries") != 0;
  out.merge = vm.count("merge") != 0;
  out.overwrite = vm.count("overwrite") != 0;
  out.force = vm.count("force") != 0;
  out.create = vm.count("create") != 0;
  out.database = optional_string(vm, "database");
  out.file = optional_string(vm, "file");
  out.to_plugin = optional_string(vm, "to-plugin");
  out.to_alias = optional_string(vm, "to-alias");
  out.to_context = optional_string(vm, "to-context");
  out.to_key = optional_string(vm, "to-key");

  if (out.database && out.database.value().empty()) {
    error = "--database needs a file name";
    return false;
  }
  if (out.show_private && !out.values) {
    error = "--show-private goes with --values";
    return false;
  }
  if (out.to_plugin && out.to_plugin.value().empty()) {
    error = "--to-plugin needs a module name";
    return false;
  }
  if (verb == "rename") {
    if (!out.to_plugin && !out.to_alias && !out.to_context && !out.to_key) {
      error = "say what to rename to: --to-alias, --to-plugin, --to-context or --to-key";
      return false;
    }
    if (out.selection.empty()) {
      error = "say what to rename: --plugin and --alias (and --context, --key)";
      return false;
    }
    if (out.to_context && !out.selection.context) {
      error = "--to-context needs --context: the context to rename";
      return false;
    }
    if (out.to_key && (!out.selection.key || !out.selection.context)) {
      error = "--to-key needs --context and --key: the entry to rename";
      return false;
    }
    if (out.merge && out.overwrite) {
      error = "--merge and --overwrite cannot both be given";
      return false;
    }
  }
  return true;
}

bool parse(const std::vector<std::string> &args, options &out, std::string &error) {
  if (args.empty()) {
    error = "say what to do: list, export, import, delete, rename or prune";
    return false;
  }
  try {
    const po::options_description desc = describe_options();
    std::vector<std::string> rest(args.begin() + 1, args.end());
    po::variables_map vm;
    // No positional arguments: a stray word is an error, not ignored.
    const po::positional_options_description none;
    po::store(po::command_line_parser(rest)
                  .options(desc)
                  .positional(none)
                  .style(po::command_line_style::default_style & ~po::command_line_style::allow_guessing)
                  .run(),
              vm);
    po::notify(vm);
    return read_options(args.front(), vm, out, error);
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

int run(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err, std::istream &in) {
  try {
    if (opts.verb == "list") return do_list(store, opts, out, err);
    if (opts.verb == "export") return do_export(store, opts, out, err);
    if (opts.verb == "import") return do_import(store, opts, out, err, in);
    if (opts.verb == "delete") return do_delete(store, opts, out, err);
    if (opts.verb == "rename") return do_rename(store, opts, out, err);
    if (opts.verb == "prune") return do_prune(store, opts, out, err);
    if (opts.verb == "help") {
      out << usage();
      return exit_ok;
    }
    err << "Unknown verb: " << opts.verb << std::endl;
    return exit_usage;
  } catch (const std::exception &e) {
    err << "Storage error: " << utf8::utf8_from_native(e.what()) << std::endl;
    return exit_failed;
  }
}

std::unique_ptr<storage_admin> make_store(const path_instance &path, const logging::logger_instance &logger, const boost::optional<std::string> &database) {
#ifdef NSCP_HAVE_SQLITE
  typedef storage_sqlite_backend backend_type;
#else
  typedef storage_file_backend backend_type;
#endif
  std::unique_ptr<storage_admin> store(new backend_type(path, logger));
  if (!database) return store;
  const boost::filesystem::path file = boost::filesystem::absolute(database.value());
  const boost::filesystem::path own(store->location());
  // The agent's own store by another name is the agent's own: an old
  // nsclient.db is imported into it, and it is the service account's.
  boost::system::error_code ec;
  if (file.lexically_normal() == own.lexically_normal() || boost::filesystem::equivalent(file, own, ec)) return store;
  return backend_type::standalone(path, logger, file.string());
}

}  // namespace storage_cli
}  // namespace core
}  // namespace nsclient
