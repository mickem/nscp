// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_files.hpp"

#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <files/safe_file.hpp>
#include <memory>
#include <nscapi/nscapi_program_options.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/helpers.hpp>
#include <str/utf8.hpp>

#include "file_finder.hpp"
#include "filter.hpp"

namespace po = boost::program_options;

namespace check_files_command {

void check(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
           const check::access::path_policy &access) {
  modern_filter::data_container data;
  modern_filter::cli_helper<file_filter::filter> filter_helper(request, response, data);
  std::vector<std::string> file_list, file_aliases;
  std::string files_string;
  std::string mode;
  file_finder::scanner_context context;
  context.max_depth = -1;
  std::string total;
  bool ignore_missing = false;

  file_filter::filter filter;
  filter_helper.add_options("", "", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${problem_count}/${count} files (${problem_list})", "${name}", "${name}", "No files found",
                           "%(status): All %(count) files are ok");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("path", po::value<std::vector<std::string> >(&file_list), "The path to search for files under.\nNotice that specifying multiple path will create an aggregate set you will not check each path individually."
        "In other words if one path contains an error the entire check will result in error.")
    ("file", po::value<std::vector<std::string> >(&file_aliases), "Alias for path.")
    ("paths", po::value<std::string>(&files_string), "A comma separated list of paths to scan")
    ("pattern", po::value<std::string>(&context.pattern)->default_value("*.*"), "The pattern of files to search for (works like a filter but is faster and can be combined with a filter).\n"
        "This is a file mask, not a path: while 'file access' in [/settings/disk] is restricted it may not contain a path separator or '..', since the "
        "scan root is what was held against the allow list.")
    ("max-depth", po::value<int>(&context.max_depth), "Maximum depth to recurse")
    ("total", po::value(&total)->implicit_value("filter"), "Include the total of either (filter) all files matching the filter or (all) all files regardless of the filter")
    ("ignore-missing", po::value<bool>(&ignore_missing)->implicit_value(true)->default_value(false),
        "Silently skip top-level paths that do not exist, instead of failing the whole check. Intended for directories that are legitimately absent "
        "some of the time. Implies empty-state=ok, so a scan whose paths are all missing reports OK rather than UNKNOWN (pass empty-state= to choose "
        "a different one).")
  ;
  // clang-format on

  // Ensure "now" is current for age/relative-date fields. The where-engine only
  // resets it when it parses an expression, so a filter-less scan would
  // otherwise see now == 0 and compute a nonsensical (negative) age.
  parsers::where::constants::reset();
  context.now = parsers::where::constants::get_now();

  if (!filter_helper.parse_options()) return;

  // See check_drivesize: ignoring missing paths only helps if an entirely
  // empty result is OK too, otherwise the false CRITICAL becomes a false
  // UNKNOWN. An explicit empty-state= still wins.
  if (ignore_missing && data.empty_state == "unknown") data.empty_state = "ok";
  context.ignore_missing = ignore_missing;

  // path=, file= and paths= add up. Each has storage of its own: two options
  // storing into one vector would have the second replace the first, and
  // boost::split clears what it is handed, so a root the caller named would
  // go unscanned without a word.
  file_list.insert(file_list.end(), file_aliases.begin(), file_aliases.end());
  if (!files_string.empty()) {
    std::vector<std::string> listed;
    boost::split(listed, files_string, boost::is_any_of(","));
    file_list.insert(file_list.end(), listed.begin(), listed.end());
  }

  if (file_list.empty()) return nscapi::protobuf::functions::set_response_bad(*response, "No path specified");

  // Hold every scan root against [/settings/disk] 'file access' before the
  // walk starts. Only the root needs checking: recursive_scan skips symbolic
  // links - directories and files alike, on both platforms - so everything it
  // yields is genuinely beneath a root which passed, and the inner loop stays
  // free of policy work.
  //
  // That holds when the list allows the root as a directory. A wildcard entry
  // allows what it matches and nothing inside it, so a directory which got in
  // that way is refused rather than scanned: even max-depth=0 lists its files.
  for (std::string &path : file_list) {
    const check::access::decision decision = access.resolve(path);
    if (!decision.allowed) return nscapi::protobuf::functions::set_response_bad(*response, decision.error);
    if (!decision.whole_tree) {
      // Converted the way the scan converts it (file_finder_win.cpp), or the
      // two disagree about which directory a non-ASCII name is.
#ifdef WIN32
      const boost::filesystem::path root(utf8::cvt<std::wstring>(decision.value));
#else
      const boost::filesystem::path root(decision.value);
#endif
      if (!check::access::path_policy::known_not_a_directory(root))
        return nscapi::protobuf::functions::set_response_bad(*response, access.tree_refusal(path));
    }
    path = decision.value;
  }

  // `pattern` is a file mask, and the Windows scanner builds its search string
  // by concatenating it onto the directory it is walking. A pattern carrying
  // separators or `..` therefore enumerates a tree the allow list never saw -
  // the root passed the gate and the pattern then walked out of it. Only the
  // root is held against the policy, so the pattern has to stay a mask.
  if (access.is_restricted() &&
      (context.pattern.find('/') != std::string::npos || context.pattern.find('\\') != std::string::npos || context.pattern.find("..") != std::string::npos)) {
    return nscapi::protobuf::functions::set_response_bad(
        *response, "Refusing pattern '" + context.pattern +
                       "': it must be a file mask, not a path, while 'file access' is restricted (see [/settings/disk] in the configuration)");
  }

#ifdef WIN32
  // And whatever the mode, the scanner's search string - the root with the
  // pattern appended - has to still be on the root resolve() just admitted.
  // `path=\ pattern=\evil\share\*` joins to `\\evil\share\*`: a share on a
  // server resolve() never saw, and with `\.\pipe\x` a pipe which was never
  // held against the device check.
  for (const std::string &path : file_list) {
    if (safe_file::mask_leaves_root(path, context.pattern)) {
      return nscapi::protobuf::functions::set_response_bad(
          *response, "Refusing pattern '" + context.pattern + "': appended to '" + path + "' it names another server, share or device, not files in that folder");
    }
  }
#endif

  if (!filter_helper.build_filter(filter)) return;

  std::shared_ptr<file_filter::filter_obj> total_obj;
  if (!total.empty()) total_obj = file_filter::filter_obj::get_total(context.now);

  for (const std::string &path : file_list) {
    file_finder::recursive_scan(filter, context, path, total_obj, total == "all");
  }
  if (!context.missing_paths.empty() && !ignore_missing) {
    // One or more user-supplied top-level paths could not be opened. Surface
    // this as UNKNOWN with the offending path(s) so operators see a clear
    // error instead of a misleading OK / "No files found" (issue #613).
    std::string joined;
    for (const std::string &p : context.missing_paths) {
      if (!joined.empty()) joined += ", ";
      joined += p;
    }
    return nscapi::protobuf::functions::set_response_bad(*response, "Path was not found: " + joined);
  }
  if (total_obj) {
    filter.match(total_obj);
  }
  filter_helper.post_process(filter);
}

}  // namespace check_files_command
