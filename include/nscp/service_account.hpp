// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <cctype>
#include <functional>
#include <string>
#include <vector>

// Which account the service runs as, and what a command run by somebody else
// (an administrator, root) has to do or say for that account to be able to use
// what the command creates.
//
// The rules and the wording are here, free of any platform API, so they can be
// tested everywhere; win/service_account.hpp asks Windows the questions and
// socket_helpers::adopt_file_owner is the Unix side.
namespace nsclient {
namespace service_account {

struct identity {
  enum class kind {
    // LocalSystem: SYSTEM is on every access list the agent writes already.
    local_system,
    // An account of its own, with the SID in `sid`.
    account,
    // Not known: `problem` says why. Nobody is granted anything on a guess.
    unknown,
  };
  kind type = kind::unknown;
  std::string name;     // as the service is configured, or as Windows names it
  std::string sid;      // S-1-...
  std::string problem;  // for a person: "the service NSCP is not installed"

  static identity local_system() {
    identity ret;
    ret.type = kind::local_system;
    ret.name = "LocalSystem";
    ret.sid = "S-1-5-18";
    return ret;
  }
  static identity unknown(const std::string &problem) {
    identity ret;
    ret.problem = problem;
    return ret;
  }
};

inline std::string to_lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](const char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
  return value;
}

inline bool starts_with(const std::string &value, const std::string &prefix) { return value.compare(0, prefix.size(), prefix) == 0; }

// Whether a SID may be given an entry of its own on a folder that is otherwise
// for SYSTEM and Administrators. A list of what a service can run as rather
// than of what is too wide, so a group (Users, Everyone, Authenticated Users)
// is never let in, whatever the lookup came back with.
inline bool is_service_sid(const std::string &sid) {
  if (sid == "S-1-5-19" || sid == "S-1-5-20") return true;  // LocalService, NetworkService
  if (sid == "S-1-5-80-0") return false;                    // every service there is
  return starts_with(sid, "S-1-5-21-")                      // a local, domain or managed service account
         || starts_with(sid, "S-1-5-80-")                   // a virtual account, NT SERVICE\<name>
         || starts_with(sid, "S-1-12-1-");                  // an Entra ID account
}

// Looks a name up: the SID (S-1-...) when it names a single account, else
// false and why.
typedef std::function<bool(const std::string &name, std::string &sid, std::string &error)> sid_lookup;

// The account behind the "log on as" name of a service. `computer` is what
// this machine is called: the "." of .\user is not something a lookup knows.
inline identity from_start_name(const std::string &start_name, const std::string &computer, const sid_lookup &lookup) {
  const std::string lower = to_lower(start_name);
  // No name is how a service is given LocalSystem.
  if (lower.empty() || lower == "localsystem" || lower == ".\\localsystem" || lower == "nt authority\\system") return identity::local_system();
  identity ret;
  ret.name = start_name;
  // The spelling the service manager uses, which differs from the display name
  // ("LOCAL SERVICE") and from what they are called on a localised Windows.
  if (lower == "nt authority\\localservice" || lower == "nt authority\\local service") {
    ret.sid = "S-1-5-19";
  } else if (lower == "nt authority\\networkservice" || lower == "nt authority\\network service") {
    ret.sid = "S-1-5-20";
  } else {
    const std::string name = starts_with(start_name, ".\\") ? computer + start_name.substr(1) : start_name;
    std::string error;
    if (!lookup(name, ret.sid, error)) {
      return identity::unknown("the service runs as " + start_name + ", which could not be looked up" + (error.empty() ? "" : ": " + error));
    }
  }
  if (ret.sid == "S-1-5-18") return identity::local_system();
  if (!is_service_sid(ret.sid)) return identity::unknown("the service runs as " + start_name + " (" + ret.sid + "), which is not an account of its own");
  ret.type = identity::kind::account;
  return ret;
}

// The SID that gets an entry next to SYSTEM and Administrators; empty when
// nobody does.
inline std::string extra_entry(const identity &service) {
  return service.type == identity::kind::account && is_service_sid(service.sid) ? service.sid : std::string();
}

// What giving the service's account an entry on a file or folder came to.
enum class grant_result {
  not_needed,  // nobody to grant, or the account has an entry already
  granted,
  failed,
};

// The program in a service's command line.
inline std::string executable_of(const std::string &command_line) {
  const std::string::size_type start = command_line.find_first_not_of(' ');
  if (start == std::string::npos) return std::string();
  if (command_line[start] == '"') {
    const std::string::size_type end = command_line.find('"', start + 1);
    return end == std::string::npos ? command_line.substr(start + 1) : command_line.substr(start + 1, end - start - 1);
  }
  const std::string::size_type exe = to_lower(command_line).find(".exe", start);
  return exe == std::string::npos ? command_line.substr(start) : command_line.substr(start, exe + 4 - start);
}

// Whether a program is the agent itself. Other programs run this code too: the
// installer's custom actions are msiexec.exe, which is also the program of the
// Windows Installer service, and that one always runs as LocalSystem.
inline bool is_agent_program(const std::string &program) {
  const std::string::size_type slash = program.find_last_of("\\/");
  return to_lower(slash == std::string::npos ? program : program.substr(slash + 1)) == "nscp.exe";
}

// Which service's account it is that matters to this process.
enum class service_choice {
  by_default_name,  // the one with the default name
  by_own_program,   // the one that runs this program; failing that, as if this process were not the agent
  not_installed,
};

// The default name can belong to another installation, or to none: for the
// agent, a service that runs this very program is the one that uses its files.
// Any other program has no service of its own to look for.
inline service_choice choose_service(const bool default_exists, const std::string &default_command_line, const std::string &own_program) {
  const bool runs_own_program = default_exists && to_lower(executable_of(default_command_line)) == to_lower(own_program);
  if (!runs_own_program && is_agent_program(own_program)) return service_choice::by_own_program;
  return default_exists ? service_choice::by_default_name : service_choice::not_installed;
}

// The account whose entry stays on a folder while the service's account is not
// known; empty when none does. That is the state the agent, or an
// administrator, leaves for such a service: SYSTEM or Administrators owns the
// folder, it inherits nothing, and one account of its own is let in besides
// them. Only an administrator can have brought it about. A folder somebody
// else made keeps its owner, and one that inherits says nothing about who was
// let in on purpose. `extra` is everybody else the list lets in, as SIDs.
inline std::string entry_to_keep(const bool owner_trusted, const bool inherits, const std::vector<std::string> &extra) {
  if (!owner_trusted || inherits || extra.empty() || !is_service_sid(extra.front())) return std::string();
  for (const std::string &sid : extra) {
    if (sid != extra.front()) return std::string();
  }
  return extra.front();
}

// The private key of the CA the agent generates, in the security folder beside
// ca.pem (socket_helpers::ca_key_path). It mints client certificates and the
// service never reads it, so the service's account is kept out of it.
constexpr const char *generated_ca_key = "ca-key.pem";

// ----- what is said when it cannot be fixed ----------------------------------

struct created_path {
  std::string path;
  bool directory;
};

// The command that gives `trustee` what the service needs.
inline std::string icacls_hint(const created_path &what, const std::string &trustee) {
  return "icacls \"" + what.path + "\" /grant \"" + trustee + (what.directory ? ":(OI)(CI)M\"" : ":M\"");
}

// `subject cannot use A and B. Fix it with: <one command for each>`: the one
// sentence every command ends up with.
inline std::string no_access_warning(const std::string &subject, const std::vector<created_path> &paths,
                                     const std::function<std::string(const created_path &)> &command) {
  if (paths.empty()) return std::string();
  std::string names, commands;
  for (const created_path &p : paths) {
    names += (names.empty() ? "" : " and ") + p.path;
    commands += (commands.empty() ? "" : " && ") + command(p);
  }
  return subject + " cannot use " + names + ". Fix it with: " + commands;
}

// For what was made for SYSTEM and Administrators (or inherits that) while the
// service's account is not known. Empty when it is.
inline std::string unknown_account_warning(const identity &service, const std::vector<created_path> &paths) {
  if (service.type != identity::kind::unknown) return std::string();
  const std::string text = no_access_warning("Could not tell which account the service runs as (" + service.problem + "). Unless it is LocalSystem, it", paths,
                                             [](const created_path &p) { return icacls_hint(p, "ACCOUNT"); });
  return text.empty() ? text : text + " (where ACCOUNT is the service's)";
}

// For a folder that is left with the entry it had (entry_to_keep).
inline std::string kept_entry_warning(const identity &service, const std::string &sid, const std::string &folder) {
  return "Could not tell which account the service runs as (" + service.problem + "); left the entry for " + sid + " on " + folder + " in place";
}

// For the key of a generated CA that is not out of the service's reach.
inline std::string ca_key_warning(const std::string &key) {
  return "Could not restrict " + key +
         ", the private key of a generated CA, to SYSTEM and Administrators. The account the service runs as must not be able to read it. Fix it with: "
         "icacls \"" +
         key + "\" /setowner *S-1-5-32-544 && icacls \"" + key + "\" /inheritance:r /grant:r *S-1-5-18:F *S-1-5-32-544:F";
}

// For a folder made on Windows by somebody who is neither an administrator nor
// the service: restricting it would shut them out, and handing it over is not
// theirs to do.
inline std::string not_elevated_warning(const std::string &folder) {
  return folder +
         " was created without administrator rights, so it has the permissions of the folder it is in: every user who can read that one can read what "
         "is stored, and the service may not be able to write it. Remove it and run this again from an elevated prompt";
}

// The access of one file or folder on Unix, as far as another account's use of
// it goes.
struct unix_owner {
  unsigned long uid;
  unsigned long gid;
  unsigned long mode;  // the permission bits
  bool directory;
};

// Whether an account that is neither root nor in any group but its own can
// read (and with `write`, write) something.
inline bool can_use(const unix_owner &what, const unsigned long uid, const unsigned long gid, const bool write) {
  if (uid == 0) return true;
  // A folder has to be entered as well.
  const unsigned long need = (write ? 06 : 04) | (what.directory ? 01 : 0);
  if (what.uid == uid) return ((what.mode >> 6) & need) == need;
  if (what.gid == gid) return ((what.mode >> 3) & need) == need;
  return (what.mode & need) == need;
}

}  // namespace service_account
}  // namespace nsclient
