// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <exception>
#include <map>
#include <string>
#include <vector>

namespace mssql_odbc {

class odbc_exception : public std::exception {
  std::string message_;

 public:
  explicit odbc_exception(std::string message) : message_(std::move(message)) {}
  const char *what() const noexcept override { return message_.c_str(); }
  std::string reason() const { return message_; }
};

// Brace-quote a connection-string value if it contains characters the ODBC
// driver manager would otherwise misparse (';', '{', '}' or leading space).
std::string quote_connection_value(const std::string &value);

struct connection_info {
  std::string server = "localhost";  // host, host\INSTANCE or host,port
  std::string database;              // optional initial catalog
  std::string user;                  // user+password empty => Trusted_Connection=yes
  std::string password;
  std::string driver;                 // empty => auto-detect via pick_driver()
  std::string raw_connection_string;  // full override; wins over everything else
  bool trust_server_cert = true;      // TrustServerCertificate=yes (modern drivers only)
  std::string encrypt;                // ""|"yes"|"no"; emitted only if set (modern drivers only)
  int login_timeout = 10;             // seconds, SQL_ATTR_LOGIN_TIMEOUT
  int query_timeout = 30;             // seconds, SQL_ATTR_QUERY_TIMEOUT

  // Connect over TCP only, never named pipes: set by resolve_request_mode()
  // for a server the request named (see there).
  bool force_tcp = false;

  // Named servers from [/settings/mssql/targets] (name = server), selected by
  // a request with target=<name>. Settings only.
  std::map<std::string, std::string> targets;

  // Not connection parameters: set by add_connection_options() for
  // resolve_request_mode(). `target` is the request's target=;
  // `inline_options` lists the destination options the request named itself
  // (server, driver, encrypt, trust-cert); the *_from_request flags whether it
  // named user= / password=.
  std::string target;
  std::vector<std::string> inline_options;
  bool user_from_request = false;
  bool password_from_request = false;

  std::string to_connection_string(const std::string &resolved_driver) const;
};

// Whether `info` holds a value the connection-string builder cannot emit
// safely. Returns the error, or "" when every value is usable.
//
// Most values are brace-quoted by quote_connection_value(), but two are not:
// `driver` sits inside the braces of Driver={...} and `encrypt` is emitted as
// is. A ';' (or a brace) in either would end the attribute and let the value
// append attributes of its own - `encrypt=no;Trusted_Connection=yes` would
// switch a request's own SQL login to integrated authentication as the
// agent's account. So `encrypt` must be one of the values the drivers define
// and `driver` must not contain ';', '{', '}' or a control character.
//
// Only what would be emitted is checked: nothing when a connection string is
// in charge, and `encrypt` only for a driver that is given it (an empty
// `driver` is auto-detected and may be one), so a leftover setting nobody
// uses does not fail every check.
std::string connection_option_error(const connection_info &info);

// Decide how a check request connects, adjusting `info` (the configured
// defaults with the request's options applied) in place. Returns the refusal
// message, or "" when the request may connect.
//
// Configured credentials never leave the configured connection, and a
// connection the request describes never inherits them:
//
//  - Target mode: the request names no destination option. It connects as
//    configured in /settings/mssql - the configured login, a configured
//    connection string, or Windows integrated authentication as the agent's
//    account - optionally to another server listed in
//    [/settings/mssql/targets] (target=<name>), and may only choose the
//    database, the timeouts and a SQL login of its own. It may not select
//    integrated authentication itself: an explicitly empty user= would turn
//    a configured SQL login into the agent's account.
//  - Inline mode: the request names server=, driver=, encrypt= or
//    trust-cert=. It must bring its own SQL login (user= and password=, user
//    not empty: integrated authentication is never available inline), and a
//    configured connection string is dropped, since it carries configured
//    credentials and would win over everything the request said. The server
//    is reached over TCP only: a named pipe is SMB, which authenticates as
//    the agent's account whatever SQL login the request brought, so an
//    np: or UNC server is refused and a plain one is pinned to TCP.
std::string resolve_request_mode(connection_info &info);

struct cell {
  std::string text;
  bool null = false;
};

// A fully materialized result set. Check result sets are small, and
// materializing lets check_mssql_query get columns and rows from one execute.
struct result {
  std::vector<std::string> columns;
  std::vector<std::vector<cell>> rows;

  std::size_t find_column(const std::string &col) const;  // throws odbc_exception if absent
  std::string get_string(std::size_t row, const std::string &col) const;
  long long get_int(std::size_t row, const std::string &col) const;
  bool is_null(std::size_t row, const std::string &col) const;
  // Positional accessors for result sets whose column names are unreliable
  // (DBCC output is localized on non-English servers).
  std::string get_string(std::size_t row, std::size_t col) const;
  long long get_int(std::size_t row, std::size_t col) const;
};

// RAII ODBC session (HENV + HDBC). Uses the wide (W) ODBC API throughout and
// converts to UTF-8 at the boundary.
class session {
 public:
  explicit session(connection_info info);
  ~session();
  session(const session &) = delete;
  session &operator=(const session &) = delete;

  // SQLDriverConnectW with SQL_ATTR_LOGIN_TIMEOUT; throws odbc_exception with
  // the full SQLGetDiagRecW chain ("[state/native] message, ...") on failure.
  void connect();
  // One HSTMT per call with SQL_ATTR_QUERY_TIMEOUT; throws odbc_exception.
  result execute(const std::string &sql);

  static std::vector<std::string> installed_drivers();
  static std::string pick_driver(const std::vector<std::string> &installed);

 private:
  connection_info info_;
  void *env_ = nullptr;  // SQLHENV
  void *dbc_ = nullptr;  // SQLHDBC
  bool connected_ = false;
};

}  // namespace mssql_odbc
