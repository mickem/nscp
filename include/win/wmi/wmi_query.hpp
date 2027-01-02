// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <WbemCli.h>
#include <atlbase.h>

#include <boost/lexical_cast.hpp>
#include <boost/optional.hpp>
#include <error/error.hpp>
#include <list>
#include <string>
#include <threads/stop_signal.hpp>
#include <utility>

namespace wmi_impl {
class ComError {
 public:
  static std::wstring getWMIError(HRESULT hres) {
    switch (hres) {
      case S_OK:
        return L"";
      case WBEM_E_ACCESS_DENIED:
        return _T("The current user does not have permission to view the result set.");
      case WBEM_E_FAILED:
        return _T("This indicates other unspecified errors.");
      case WBEM_E_INVALID_PARAMETER:
        return _T("An invalid parameter was specified.");
      case WBEM_E_INVALID_QUERY:
        return _T("The query was not syntactically valid.");
      case WBEM_E_INVALID_QUERY_TYPE:
        return _T("The requested query language is not supported.");
      case WBEM_E_OUT_OF_MEMORY:
        return _T("There was not enough memory to complete the operation.");
      case WBEM_E_SHUTTING_DOWN:
        return _T("Windows Management service was stopped and restarted. A new call to ConnectServer is required.");
      case WBEM_E_TRANSPORT_FAILURE:
        return _T("This indicates the failure of the remote procedure call (RPC) link between the current process and Windows Management.");
      case WBEM_E_NOT_FOUND:
        return _T("The query specifies a class that does not exist.");
      default:
        return L"Unknown error.";
    }
  }
  static std::string getComError(HRESULT hr);
};

class wmi_exception : public std::exception {
  std::string message_;
  HRESULT code_;

 public:
  wmi_exception(const HRESULT code, const std::string& str) : code_(code) { message_ = str + ":" + error::format::from_system(code); }
  wmi_exception(const wmi_exception&) noexcept = default;
  wmi_exception& operator=(const wmi_exception&) noexcept = default;
  wmi_exception(wmi_exception&&) noexcept = default;
  wmi_exception& operator=(wmi_exception&&) noexcept = default;
  ~wmi_exception() noexcept override = default;
  const char* what() const noexcept override { return message_.c_str(); }

  const std::string& reason() const noexcept { return message_; }
  HRESULT get_code() const noexcept { return code_; }
};

// Thrown by query::execute(HANDLE) and row_enumerator::has_next() when the
// abort event handed to execute() is signalled while the query is in flight.
// Deliberately NOT a wmi_exception: callers treat those as provider failures
// (log an error, disable the collector) and an abort is neither, so a
// `catch (const wmi_exception&)` must not see it. It is a
// threads::stop_requested so that a platform-neutral collector loop can
// recognise the abort without naming WMI.
class wmi_aborted : public threads::stop_requested {
 public:
  const char* what() const noexcept override { return "WMI query aborted"; }
};

struct row {
  CComPtr<IWbemClassObject> row_obj;
  const std::list<std::string>& columns;
  explicit row(const std::list<std::string>& columns) : row_obj(), columns(columns) {}

  std::string get_string(const std::string& col) const;
  std::string to_string() const;
  // For mandatory fields: throws when the property is NULL (WMI returns NULL
  // for optional properties it has no sample for, e.g. Win32_Processor.LoadPercentage).
  long long get_int(const std::string& col) const;
  // For a counter of a Win32_PerfRawData_* class: get_int, but a 32-bit
  // property is read as the unsigned number it is. WMI hands those over as
  // signed, so get_int turns negative at 2^31. Such a counter starts over at
  // 2^32, which is left as it is: a reader takes it for an ordinary restart.
  long long get_counter(const std::string& col) const;
  // Whether get_counter() reads the column from 32 bits, so that the counter
  // starts over at 4294967296.
  bool is_32_bit(const std::string& col) const;
  // For optional fields: boost::none when the property is NULL or unset; still
  // throws for a property that does not exist or a value that is not numeric.
  boost::optional<long long> get_int_opt(const std::string& col) const;
  // A real (CIM_REAL32 / CIM_REAL64) property as a double, read from the
  // variant itself rather than through get_string(), whose text form follows
  // the user's locale (a decimal comma). boost::none when it is NULL; throws
  // like get_int_opt for a missing property or one that is not a number.
  boost::optional<double> get_float_opt(const std::string& col) const;
  // For fields that differ between Windows versions or drivers: a property
  // this version does not have (Get fails), one that is NULL, or one that is
  // not numeric reads as the default instead of failing the whole row.
  std::string get_string_or_empty(const std::string& col) const;
  long long get_int_or(const std::string& col, long long def) const;
};

struct row_enumerator {
  row row_instance;
  CComPtr<IEnumWbemClassObject> enumerator_obj;
  // Optional, not owned. When set the enumerator was opened semisynchronously
  // and has_next() pulls rows with a bounded wait, checking this event between
  // waits; once it is signalled the enumerator is released (which cancels the
  // outstanding WMI operation) and wmi_aborted is thrown. Null means the
  // classic blocking enumeration.
  HANDLE abort_event;
  explicit row_enumerator(const std::list<std::string>& columns, HANDLE abort_event = nullptr)
      : row_instance(columns), enumerator_obj(), abort_event(abort_event) {}
  bool has_next();
  row& get_next();
};
struct header_enumerator {
  CComPtr<IEnumWbemClassObject> enumerator_obj;
  header_enumerator() : enumerator_obj() {}
  std::list<std::string> get() const;
};
struct wmi_service {
  CComPtr<IWbemServices> service;
  // Keeps the COAUTHIDENTITY set on `service` alive for as long as the proxy.
  std::shared_ptr<void> proxy_identity;
  std::string ns;
  std::string username;
  std::string password;
  bool is_initialized;
  wmi_service(std::string ns, std::string username, std::string password)
      : service(), ns(std::move(ns)), username(std::move(username)), password(std::move(password)), is_initialized(false) {}
  CComPtr<IWbemServices>& get();
};
struct query {
  std::string wql_query;
  wmi_service instance;
  std::list<std::string> columns;
  query(std::string wql_query, const std::string& ns, const std::string& username, const std::string& password)
      : wql_query(std::move(wql_query)), instance(ns, username, password) {}

  std::list<std::string> get_columns();
  row_enumerator execute();
  // Abortable variant for background collectors: the query runs in WMI's
  // semisynchronous mode and the returned enumerator watches abort_event (a
  // manual-reset event, typically a threads::stop_signal handle) so a stop
  // request interrupts a stalled provider within one poll interval instead of
  // holding the calling thread until WMI answers. Throws wmi_aborted if the
  // event is already signalled, or from has_next() once it becomes so. A null
  // handle behaves exactly like execute().
  row_enumerator execute(HANDLE abort_event);
};

struct instances {
  std::string super_class;
  wmi_service instance;
  std::list<std::string> columns;
  instances(std::string super_class, const std::string& ns, const std::string& username, const std::string& password)
      : super_class(std::move(super_class)), instance(ns, username, password) {}
  row_enumerator get();
};
struct classes {
  std::string super_class;
  wmi_service instance;
  std::list<std::string> columns;
  classes(std::string super_class, const std::string& ns, const std::string& username, const std::string& password)
      : super_class(std::move(super_class)), instance(ns, username, password) {}
  row_enumerator get();
};
}  // namespace wmi_impl