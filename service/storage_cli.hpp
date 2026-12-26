// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <boost/program_options.hpp>
#include <iosfwd>
#include <memory>
#include <nsclient/logger/logger.hpp>
#include <string>
#include <vector>

#include "path_manager.hpp"
#include "storage_admin.hpp"

namespace nsclient {
namespace core {
namespace storage_cli {

// `nscp storage <verb>`: list, export, import, delete, rename and prune what
// modules keep in the core's store, from the command line of the host itself.
// It opens the store file directly (for SQLite beside a running agent, which
// is safe). It is a core command line verb only: nothing registers it for
// remote execution, so neither NRPE nor the REST API can reach it, and it
// relies on the file permissions of the data directory like the agent does.
//
// Everything but opening the store is here, apart from cli_parser, so it can
// be driven without a process: run() takes the store and the streams.

// The process exit code.
enum exit_code {
  exit_ok = 0,
  // The store or a file could not be read or written.
  exit_failed = 1,
  // The arguments do not make sense (unknown verb, options that do not go
  // together, ...). Nothing was opened.
  exit_usage = 2,
  // The operation was refused: a conflict, a delete of everything without
  // --all, a selection naming several owners to rename, an export file that
  // exists. Nothing was changed.
  exit_refused = 3,
  // Another process holds the database. Nothing was changed; try again.
  exit_busy = 4,
  // There is no store where it was looked for (the message names the file).
  // Nothing was created. Its own code, so a script can tell "nothing there"
  // from an error, and an empty listing is always one that was read.
  exit_not_found = 5
};

struct options {
  std::string verb;
  storage_selection selection;
  bool all = false;
  bool dry_run = false;
  bool json = false;
  bool values = false;
  bool show_private = false;
  bool expired = false;
  bool entries = false;
  bool merge = false;
  bool overwrite = false;
  bool force = false;
  bool create = false;
  // --database: the store to work on, instead of the agent's.
  boost::optional<std::string> database;
  boost::optional<std::string> file;
  boost::optional<std::string> to_plugin;
  boost::optional<std::string> to_alias;
  boost::optional<std::string> to_context;
  boost::optional<std::string> to_key;
};

// The options `nscp storage` takes besides the common ones.
boost::program_options::options_description describe_options();
// The verbs and what they do, for help.
std::string usage();
bool is_verb(const std::string &verb);
// Fills `out` from what was parsed; false, with why, for an unknown verb or
// options that do not apply to the verb or do not go together.
bool read_options(const std::string &verb, const boost::program_options::variables_map &vm, options &out, std::string &error);
// The two above over an argument list (verb first), for tests.
bool parse(const std::vector<std::string> &args, options &out, std::string &error);

// Runs the verb against `store`. Machine readable output (listings, --json,
// an export without --file) goes to `out` only; messages, warnings and errors
// to `err`. `in` is read by an import without --file.
int run(storage_admin &store, const options &opts, std::ostream &out, std::ostream &err, std::istream &in);

// The store this build keeps (SQLite, or the file store when built without),
// where the agent keeps it; or, with `database`, the one in that file.
std::unique_ptr<storage_admin> make_store(const path_instance &path, const logging::logger_instance &logger,
                                          const boost::optional<std::string> &database = boost::none);

}  // namespace storage_cli
}  // namespace core
}  // namespace nsclient
