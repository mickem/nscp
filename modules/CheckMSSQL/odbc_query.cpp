// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "odbc_query.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <regex>
#include <str/utf8.hpp>
#include <vector>

// clang-format off
// windows.h must precede sql.h: sqltypes.h builds on the Win32 typedefs and
// does not compile without them. Keep clang-format from alphabetising these.
// Elsewhere the same two headers come from unixODBC.
#ifdef WIN32
#include <windows.h>
#endif
#include <sql.h>
#include <sqlext.h>
// clang-format on

namespace mssql_odbc {

namespace {

// The wide ODBC API is UTF-16 on every platform the module builds on: the
// Windows driver manager by definition, and unixODBC with Microsoft's driver
// by its default build (SQLWCHAR is a 16-bit unsigned short there, while
// wchar_t is 32 bits). So text crosses the API as SQLWCHAR units, never as a
// wchar_t string cast in place.
#ifdef WIN32
std::string to_utf8(const SQLWCHAR *str, std::size_t len) { return utf8::cvt<std::string>(std::wstring(reinterpret_cast<const wchar_t *>(str), len)); }

// NUL-terminated, for the SQL_NTS arguments.
std::vector<SQLWCHAR> to_sqlw(const std::string &text) {
  const std::wstring wide = utf8::cvt<std::wstring>(text);
  std::vector<SQLWCHAR> out(wide.begin(), wide.end());
  out.push_back(0);
  return out;
}
#else
std::string to_utf8(const SQLWCHAR *str, std::size_t len) {
  std::wstring wide;
  wide.reserve(len);
  for (std::size_t i = 0; i < len; ++i) {
    const unsigned int unit = str[i];
    if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < len && str[i + 1] >= 0xDC00 && str[i + 1] <= 0xDFFF) {
      const unsigned int low = str[++i];
      wide.push_back(static_cast<wchar_t>(0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00)));
    } else if (unit >= 0xD800 && unit <= 0xDFFF) {
      wide.push_back(static_cast<wchar_t>(0xFFFD));  // a surrogate without its pair
    } else {
      wide.push_back(static_cast<wchar_t>(unit));
    }
  }
  return utf8::cvt<std::string>(wide);
}

// NUL-terminated, for the SQL_NTS arguments.
std::vector<SQLWCHAR> to_sqlw(const std::string &text) {
  const std::wstring wide = utf8::cvt<std::wstring>(text);
  std::vector<SQLWCHAR> out;
  out.reserve(wide.size() + 1);
  for (const wchar_t c : wide) {
    const unsigned long code = static_cast<unsigned long>(c);
    if (code >= 0x10000 && code <= 0x10FFFF) {
      out.push_back(static_cast<SQLWCHAR>(0xD800 + ((code - 0x10000) >> 10)));
      out.push_back(static_cast<SQLWCHAR>(0xDC00 + ((code - 0x10000) & 0x3FF)));
    } else if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
      out.push_back(static_cast<SQLWCHAR>(0xFFFD));
    } else {
      out.push_back(static_cast<SQLWCHAR>(code));
    }
  }
  out.push_back(0);
  return out;
}
#endif

// ODBC length-in-characters outputs (SQLGetDiagRecW, SQLDescribeColW,
// SQLDriversW) report the length *available*, not the length written: when the
// buffer is too small the driver truncates and still reports the full length.
// Never trust it - clamp to the real capacity and stop at the first NUL the
// driver actually wrote, so neither a truncating nor an under-filling driver
// can make us read past the buffer.
std::size_t safe_len(const SQLWCHAR *buffer, const std::size_t capacity, const SQLSMALLINT reported) {
  std::size_t len = reported < 0 ? 0 : static_cast<std::size_t>(reported);
  if (len > capacity) len = capacity;
  return static_cast<std::size_t>(std::find(buffer, buffer + len, 0) - buffer);
}

std::string to_utf8_safe(const std::vector<SQLWCHAR> &buffer, const SQLSMALLINT reported) {
  return to_utf8(buffer.data(), safe_len(buffer.data(), buffer.size(), reported));
}

// Collect the full diagnostic chain from a handle: "[state/native] message, ...".
std::string format_diag(SQLSMALLINT handle_type, SQLHANDLE handle) {
  // 1024 covers essentially every driver message; the two-call retry below
  // handles the rest (SQL Server messages reach 2047 characters and the driver
  // prepends its own "[Microsoft][ODBC Driver NN...]" prefixes).
  const std::size_t initial_chars = 1024;
  std::string message;
  for (SQLSMALLINT rec = 1;; rec++) {
    std::vector<SQLWCHAR> state(SQL_SQLSTATE_SIZE + 1, 0);
    std::vector<SQLWCHAR> text(initial_chars, 0);
    SQLINTEGER native = 0;
    SQLSMALLINT text_len = 0;
    if (!SQL_SUCCEEDED(SQLGetDiagRecW(handle_type, handle, rec, state.data(), &native, text.data(), static_cast<SQLSMALLINT>(text.size()), &text_len))) break;
    const std::size_t needed = text_len > 0 ? static_cast<std::size_t>(text_len) + 1 : 0;
    // Only retry when the required buffer length is still expressible in the
    // SQLSMALLINT length argument; otherwise keep (and clamp) what we have.
    if (needed > text.size() && needed <= static_cast<std::size_t>((std::numeric_limits<SQLSMALLINT>::max)())) {
      // Truncated: re-fetch the same record into a buffer sized from the
      // reported length. If the retry fails we still render the truncated text.
      std::vector<SQLWCHAR> full(needed, 0);
      SQLSMALLINT full_len = 0;
      if (SQL_SUCCEEDED(SQLGetDiagRecW(handle_type, handle, rec, state.data(), &native, full.data(), static_cast<SQLSMALLINT>(full.size()), &full_len))) {
        text.swap(full);
        text_len = full_len;
      }
    }
    if (!message.empty()) message += ", ";
    message += "[" + to_utf8_safe(state, SQL_SQLSTATE_SIZE) + "/" + std::to_string(native) + "] " + to_utf8_safe(text, text_len);
  }
  if (message.empty()) message = "unknown ODBC error";
  return message;
}

// RAII owner for an ODBC handle: frees on scope exit unless ownership has been
// handed over with release(). Keeps every error path leak-free.
struct handle_guard {
  SQLSMALLINT type;
  SQLHANDLE handle = SQL_NULL_HANDLE;
  explicit handle_guard(const SQLSMALLINT type) : type(type) {}
  ~handle_guard() {
    if (handle != SQL_NULL_HANDLE) SQLFreeHandle(type, handle);
  }
  handle_guard(const handle_guard &) = delete;
  handle_guard &operator=(const handle_guard &) = delete;
  bool alloc(SQLHANDLE parent) { return SQL_SUCCEEDED(SQLAllocHandle(type, parent, &handle)); }
  SQLHANDLE release() {
    SQLHANDLE released = handle;
    handle = SQL_NULL_HANDLE;
    return released;
  }
};

// RAII statement handle so error paths cannot leak the HSTMT.
struct statement {
  SQLHSTMT handle = SQL_NULL_HSTMT;
  explicit statement(SQLHDBC dbc) {
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &handle)))
      throw odbc_exception("Failed to allocate ODBC statement handle: " + format_diag(SQL_HANDLE_DBC, dbc));
  }
  ~statement() {
    if (handle != SQL_NULL_HSTMT) SQLFreeHandle(SQL_HANDLE_STMT, handle);
  }
  statement(const statement &) = delete;
  statement &operator=(const statement &) = delete;
};

cell fetch_cell(SQLHSTMT stmt, SQLUSMALLINT col) {
  cell c;
  // Collected as UTF-16 units and converted once: a chunk boundary may fall
  // between the two halves of a surrogate pair.
  std::vector<SQLWCHAR> value;
  SQLWCHAR buffer[4096];
  SQLLEN indicator = 0;
  SQLRETURN ret;
  // Loop SQLGetData: long values are returned in chunks (SQL_SUCCESS_WITH_INFO
  // + truncation) until SQL_SUCCESS / SQL_NO_DATA.
  while ((ret = SQLGetData(stmt, col, SQL_C_WCHAR, buffer, sizeof(buffer), &indicator)) != SQL_NO_DATA) {
    if (!SQL_SUCCEEDED(ret)) throw odbc_exception(format_diag(SQL_HANDLE_STMT, stmt));
    if (indicator == SQL_NULL_DATA) {
      c.null = true;
      return c;
    }
    const std::size_t buffer_chars = sizeof(buffer) / sizeof(SQLWCHAR) - 1;  // minus NUL terminator
    std::size_t chars;
    if (indicator == SQL_NO_TOTAL || static_cast<std::size_t>(indicator) / sizeof(SQLWCHAR) > buffer_chars)
      chars = buffer_chars;
    else
      chars = static_cast<std::size_t>(indicator) / sizeof(SQLWCHAR);
    value.insert(value.end(), buffer, buffer + chars);
    if (ret == SQL_SUCCESS) break;
  }
  c.text = to_utf8(value.data(), value.size());
  return c;
}

}  // namespace

session::session(connection_info info) : info_(std::move(info)) {
  // Both handles stay owned by the guards until the constructor can no longer
  // fail; only then is ownership released into the (raw, header-opaque)
  // members which the destructor frees.
  handle_guard env(SQL_HANDLE_ENV);
  if (!env.alloc(SQL_NULL_HANDLE)) throw odbc_exception("Failed to allocate ODBC environment handle");
  SQLSetEnvAttr(static_cast<SQLHENV>(env.handle), SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
  handle_guard dbc(SQL_HANDLE_DBC);
  if (!dbc.alloc(env.handle)) throw odbc_exception("Failed to allocate ODBC connection handle: " + format_diag(SQL_HANDLE_ENV, env.handle));
  env_ = env.release();
  dbc_ = dbc.release();
}

session::~session() {
  if (dbc_ != nullptr) {
    if (connected_) SQLDisconnect(static_cast<SQLHDBC>(dbc_));
    SQLFreeHandle(SQL_HANDLE_DBC, static_cast<SQLHDBC>(dbc_));
  }
  if (env_ != nullptr) SQLFreeHandle(SQL_HANDLE_ENV, static_cast<SQLHENV>(env_));
}

void session::connect() {
  const auto dbc = static_cast<SQLHDBC>(dbc_);
  SQLSetConnectAttrW(dbc, SQL_ATTR_LOGIN_TIMEOUT, reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(info_.login_timeout)), 0);

  std::string driver = info_.driver;
  if (driver.empty() && info_.raw_connection_string.empty()) driver = pick_driver(installed_drivers());
  std::vector<SQLWCHAR> connection_string = to_sqlw(info_.to_connection_string(driver));

  SQLSMALLINT out_len = 0;
  const SQLRETURN ret = SQLDriverConnectW(dbc, nullptr, connection_string.data(), SQL_NTS, nullptr, 0, &out_len, SQL_DRIVER_NOPROMPT);
  if (!SQL_SUCCEEDED(ret)) throw odbc_exception(format_diag(SQL_HANDLE_DBC, dbc));
  connected_ = true;
}

result session::execute(const std::string &sql) {
  const auto dbc = static_cast<SQLHDBC>(dbc_);
  statement stmt(dbc);
  SQLSetStmtAttrW(stmt.handle, SQL_ATTR_QUERY_TIMEOUT, reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(info_.query_timeout)), 0);

  std::vector<SQLWCHAR> wsql = to_sqlw(sql);
  SQLRETURN ret = SQLExecDirectW(stmt.handle, wsql.data(), SQL_NTS);
  if (!SQL_SUCCEEDED(ret) && ret != SQL_NO_DATA) throw odbc_exception(format_diag(SQL_HANDLE_STMT, stmt.handle));

  result res;
  // A batch yields one "result" per statement, and a DML statement without
  // SET NOCOUNT ON produces a row-count result with zero columns *before* the
  // SELECT the user cares about. Skip those with SQLMoreResults so
  // "UPDATE ...; SELECT ..." reports the SELECT instead of silently returning
  // nothing. Only the first column-bearing result set is read; res.columns
  // stays empty when the batch produced none at all, which the caller reports.
  SQLSMALLINT column_count = 0;
  for (;;) {
    if (!SQL_SUCCEEDED(SQLNumResultCols(stmt.handle, &column_count))) throw odbc_exception(format_diag(SQL_HANDLE_STMT, stmt.handle));
    if (column_count > 0) break;
    const SQLRETURN more = SQLMoreResults(stmt.handle);
    if (more == SQL_NO_DATA) return res;
    if (!SQL_SUCCEEDED(more)) throw odbc_exception(format_diag(SQL_HANDLE_STMT, stmt.handle));
  }
  for (SQLUSMALLINT col = 1; col <= column_count; col++) {
    // 256 characters holds any SQL Server identifier (sysname = 128) plus room
    // for a longer expression alias; anything beyond is clamped, never over-read.
    std::vector<SQLWCHAR> name(256, 0);
    SQLSMALLINT name_len = 0, data_type = 0, decimal_digits = 0, nullable = 0;
    SQLULEN column_size = 0;
    if (!SQL_SUCCEEDED(SQLDescribeColW(stmt.handle, col, name.data(), static_cast<SQLSMALLINT>(name.size()), &name_len, &data_type, &column_size,
                                       &decimal_digits, &nullable)))
      throw odbc_exception(format_diag(SQL_HANDLE_STMT, stmt.handle));
    res.columns.push_back(to_utf8_safe(name, name_len));
  }

  while (SQL_SUCCEEDED(ret = SQLFetch(stmt.handle))) {
    std::vector<cell> row;
    row.reserve(column_count);
    for (SQLUSMALLINT col = 1; col <= column_count; col++) row.push_back(fetch_cell(stmt.handle, col));
    res.rows.push_back(std::move(row));
  }
  if (ret != SQL_NO_DATA && !SQL_SUCCEEDED(ret)) throw odbc_exception(format_diag(SQL_HANDLE_STMT, stmt.handle));
  return res;
}

std::vector<std::string> session::installed_drivers() {
  std::vector<std::string> drivers;
  // Guarded: push_back can throw, and the environment must not leak if it does.
  handle_guard env(SQL_HANDLE_ENV);
  if (!env.alloc(SQL_NULL_HANDLE)) return drivers;
  SQLSetEnvAttr(static_cast<SQLHENV>(env.handle), SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
  std::vector<SQLWCHAR> description(256, 0), attributes(256, 0);
  SQLSMALLINT desc_len = 0, attr_len = 0;
  SQLUSMALLINT direction = SQL_FETCH_FIRST;
  while (SQL_SUCCEEDED(SQLDriversW(static_cast<SQLHENV>(env.handle), direction, description.data(), static_cast<SQLSMALLINT>(description.size()), &desc_len,
                                   attributes.data(), static_cast<SQLSMALLINT>(attributes.size()), &attr_len))) {
    drivers.push_back(to_utf8_safe(description, desc_len));
    direction = SQL_FETCH_NEXT;
  }
  return drivers;
}

}  // namespace mssql_odbc

namespace mssql_odbc {

std::string quote_connection_value(const std::string &value) {
  if (value.find_first_of(";{}") == std::string::npos && (value.empty() || value.front() != ' ')) return value;
  std::string quoted = "{";
  for (const char c : value) {
    quoted += c;
    if (c == '}') quoted += '}';  // '}' is escaped by doubling inside a braced value
  }
  quoted += "}";
  return quoted;
}

namespace {

std::string lowered(const std::string &value) {
  std::string out;
  for (const char c : value) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool is_modern_driver(const std::string &driver) { return driver.compare(0, 12, "ODBC Driver ") == 0; }

bool is_legacy_driver(const std::string &driver) { return lowered(driver) == "sql server"; }

std::string joined_options(const std::vector<std::string> &options) {
  std::string named;
  for (const std::string &option : options) {
    if (named.find(option + "=") != std::string::npos) continue;
    if (!named.empty()) named += ", ";
    named += option + "=";
  }
  return named;
}

// What a server the request names may look like: host, host\INSTANCE,
// host,port or host\INSTANCE,port, where host is a DNS name, an IPv4 address
// or a bracketed IPv6 address. Nothing else - no protocol prefix, no UNC or
// pipe path - so it can be emitted behind "tcp:" without being parsed.
bool is_plain_tcp_server(const std::string &server) {
  static const std::regex shape(R"(^(\[[0-9A-Fa-f:.]+\]|[A-Za-z0-9._-]+)(\\[A-Za-z0-9_$#-]+)?(,[0-9]{1,5})?$)");
  return std::regex_match(server, shape);
}

}  // namespace

std::string connection_option_error(const connection_info &info) {
  if (!info.raw_connection_string.empty()) return "";
  for (const char c : info.driver) {
    if (c == ';' || c == '{' || c == '}' || static_cast<unsigned char>(c) < 0x20)
      return "Invalid driver name: it must not contain ';', '{', '}' or control characters";
  }
  if (!info.encrypt.empty() && (info.driver.empty() || is_modern_driver(info.driver))) {
    static const char *allowed[] = {"yes", "no", "mandatory", "optional", "strict"};
    if (std::find(std::begin(allowed), std::end(allowed), lowered(info.encrypt)) == std::end(allowed))
      return "Invalid encrypt value '" + info.encrypt + "': use yes, no, mandatory, optional or strict";
  }
  return "";
}

std::string connection_info::to_connection_string(const std::string &resolved_driver) const {
  if (!raw_connection_string.empty()) return raw_connection_string;
  // Second line of defence behind with_session(): also covers the facts round
  // and values that came from the settings. resolved_driver is checked, since
  // it is what is actually emitted.
  connection_info emitted = *this;
  emitted.driver = resolved_driver;
  const std::string invalid = connection_option_error(emitted);
  if (!invalid.empty()) throw odbc_exception(invalid);
  // The legacy driver takes no protocol prefix; it is told the network
  // library instead (DBMSSOCN is TCP/IP).
  const bool legacy = is_legacy_driver(resolved_driver);
  const std::string target = force_tcp && !legacy ? "tcp:" + server : server;
  std::string cs = "Driver={" + resolved_driver + "};Server=" + quote_connection_value(target) + ";";
  if (force_tcp && legacy) cs += "Network=DBMSSOCN;";
  if (!database.empty()) cs += "Database=" + quote_connection_value(database) + ";";
  if (user.empty() && password.empty())
    cs += "Trusted_Connection=yes;";
  else
    cs += "UID=" + quote_connection_value(user) + ";PWD=" + quote_connection_value(password) + ";";
  // Encrypt/TrustServerCertificate are only understood by the modern
  // "ODBC Driver NN for SQL Server" drivers; Driver 18 defaults Encrypt=yes,
  // which rejects the typical self-signed instance certificate.
  if (is_modern_driver(resolved_driver)) {
    if (!encrypt.empty()) cs += "Encrypt=" + encrypt + ";";
    if (trust_server_cert) cs += "TrustServerCertificate=yes;";
  }
  cs += "APP=NSClient++;";
  return cs;
}

std::string resolve_request_mode(connection_info &info) {
  // Every rule is about which options the request named; the only value
  // looked at is the shape of a server the request brings itself.
  if (info.user_from_request != info.password_from_request)
    return "user= and password= go together: name both for a SQL login of the request's own, or neither to use the configured one.";
  if (info.user_from_request && info.user.empty())
    return "An empty user= selects Windows integrated authentication as the agent's account, which a request cannot choose: leave user= and "
           "password= out to use the configured login, or pass a SQL login.";

  if (info.target_named) {
    if (!info.inline_options.empty())
      return "target= selects a server configured in [/settings/mssql/targets], so it cannot be combined with " + joined_options(info.inline_options) +
             ", which describe a connection of the request's own.";
    const auto it = info.targets.find(info.target);
    if (it == info.targets.end()) return "Unknown target '" + info.target + "': it is not defined in [/settings/mssql/targets].";
    if (!info.raw_connection_string.empty())
      return "target= cannot be used while /settings/mssql has a connection string: the connection string would win over the target's server.";
    info.server = it->second;
    return "";
  }

  if (info.inline_options.empty()) return "";

  // The request's own connection: its own server, over TCP, with its own login.
  const bool server_named = std::find(info.inline_options.begin(), info.inline_options.end(), "server") != info.inline_options.end();
  if (!server_named || !info.user_from_request)
    return "The request names its own connection (" + joined_options(info.inline_options) +
           "), so it must name the server= and supply its own SQL login with user= and password=: the credentials configured in /settings/mssql "
           "(or Windows integrated authentication as the agent's account) are only used for the connection configured there, or for a server "
           "listed in [/settings/mssql/targets] with target=.";
  if (!is_plain_tcp_server(info.server))
    return "The server '" + info.server +
           "' is not host, host\\INSTANCE or host,port: a server the request names is reached over TCP only, so a protocol prefix or a named pipe "
           "(which would connect over SMB as the agent's account) is refused.";
  info.force_tcp = true;
  info.raw_connection_string.clear();
  return "";
}

std::string session::pick_driver(const std::vector<std::string> &installed) {
  static const char *preferred[] = {"ODBC Driver 18 for SQL Server", "ODBC Driver 17 for SQL Server", "ODBC Driver 13 for SQL Server",
                                    "ODBC Driver 11 for SQL Server", "SQL Server Native Client 11.0", "SQL Server"};
  for (const char *candidate : preferred) {
    if (std::find(installed.begin(), installed.end(), candidate) != installed.end()) return candidate;
  }
  // The legacy sqlsrv32 driver ships with every Windows, so this is unreachable
  // in practice; keep it as a deterministic fallback.
  return "SQL Server";
}

std::size_t result::find_column(const std::string &col) const {
  for (std::size_t i = 0; i < columns.size(); i++) {
    if (columns[i] == col) return i;
  }
  throw odbc_exception("Column not found in result set: " + col);
}

std::string result::get_string(std::size_t row, const std::string &col) const { return get_string(row, find_column(col)); }

long long result::get_int(std::size_t row, const std::string &col) const { return get_int(row, find_column(col)); }

std::string result::get_string(std::size_t row, std::size_t col) const { return rows[row][col].text; }

long long result::get_int(std::size_t row, std::size_t col) const {
  const cell &c = rows[row][col];
  if (c.null) return 0;
  char *end = nullptr;
  const long long value = std::strtoll(c.text.c_str(), &end, 10);
  // Numeric text like "99.2" (DBCC SQLPERF) parses better as a double.
  // llround, not +0.5: the latter rounds -99.6 toward zero (-99) instead of
  // to nearest (-100).
  if (end != nullptr && *end == '.') return std::llround(std::strtod(c.text.c_str(), nullptr));
  return value;
}

bool result::is_null(std::size_t row, const std::string &col) const { return rows[row][find_column(col)].null; }

}  // namespace mssql_odbc
