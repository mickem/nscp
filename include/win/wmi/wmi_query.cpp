// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <memory>
#include <WMIUtils.h>
#include <Wbemidl.h>
#include <atlsafe.h>

#include <cstdint>
#include <error/error_com.hpp>
#include <utility>
#include <win/wmi/wmi_query.hpp>

namespace wmi_impl {
struct identity_container {
  identity_container(std::wstring domain, std::wstring username, std::wstring password)
      : domain(std::move(domain)), username(std::move(username)), password(std::move(password)) {
    setup();
  }
  identity_container(const identity_container &other) : domain(other.domain), username(other.username), password(other.password) { setup(); }
  identity_container &operator=(const identity_container &other) {
    domain = other.domain;
    username = other.username;
    password = other.password;
    setup();
    return *this;
  }

  COAUTHIDENTITY auth_identity{};
  std::wstring domain;
  std::wstring username;
  std::wstring password;

 private:
  void setup() {
    memset(&auth_identity, 0, sizeof(COAUTHIDENTITY));
    auth_identity.PasswordLength = static_cast<ULONG>(password.size());
    auth_identity.Password = const_cast<USHORT *>(reinterpret_cast<const USHORT *>(password.c_str()));
    auth_identity.UserLength = static_cast<ULONG>(username.size());
    auth_identity.User = const_cast<USHORT *>(reinterpret_cast<const USHORT *>(username.c_str()));
    auth_identity.DomainLength = static_cast<ULONG>(domain.size());
    auth_identity.Domain = const_cast<USHORT *>(reinterpret_cast<const USHORT *>(domain.c_str()));
    auth_identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
  }
};

identity_container get_identity(const std::wstring &username, const std::wstring &password) {
  const auto pos = username.find('\\');
  if (pos == std::string::npos) {
    return {L" ", username, password};
  }
  return {username.substr(0, pos), username.substr(pos + 1), password};
}

// The identity handed to CoSetProxyBlanket must stay valid until another
// identity is set or the proxy is released, so it is returned to the caller
// (type-erased) to be kept alongside the service it was set on.
std::shared_ptr<void> set_proxy_blanket(IUnknown *pProxy, const std::string &user, const std::string &password) {
  if (user.empty() || password.empty()) return std::shared_ptr<void>();
  std::shared_ptr<identity_container> auth = std::make_shared<identity_container>(get_identity(utf8::cvt<std::wstring>(user), utf8::cvt<std::wstring>(password)));
  const HRESULT hr = CoSetProxyBlanket(pProxy, RPC_C_AUTHN_DEFAULT, RPC_C_AUTHZ_DEFAULT, COLE_DEFAULT_PRINCIPAL, RPC_C_AUTHN_LEVEL_DEFAULT,
                                       RPC_C_IMP_LEVEL_IMPERSONATE, &auth->auth_identity, EOAC_NONE);
  if (FAILED(hr)) throw wmi_exception(hr, "CoSetProxyBlanket failed: " + ComError::getComError(hr));
  return auth;
}

CComPtr<IWbemServices> &wmi_service::get() {
  if (!is_initialized) {
    CComPtr<IWbemLocator> locator;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void **>(&locator));
    if (FAILED(hr)) {
      throw wmi_exception(hr, "CoCreateInstance for CLSID_WbemAdministrativeLocator failed!");
    }

    const CComBSTR strNamespace(utf8::cvt<std::wstring>(ns).c_str());
    const CComBSTR strUser(utf8::cvt<std::wstring>(username).c_str());
    const CComBSTR strPassword(utf8::cvt<std::wstring>(password).c_str());

    // @todo: WBEM_FLAG_CONNECT_USE_MAX_WAIT
    hr = locator->ConnectServer(strNamespace, username.empty() ? nullptr : strUser, password.empty() ? nullptr : strPassword, nullptr, NULL, nullptr, nullptr,
                                &service);
    if (FAILED(hr)) {
      throw wmi_exception(hr, "ConnectServer failed: namespace=" + ns + ", user=" + username);
    }

    proxy_identity = set_proxy_blanket(service, username, password);
    is_initialized = true;
  }
  return service;
}

template <class TRawType>
std::string get_array(SAFEARRAY *parray) {
  long begin, end;
  CComSafeArray<TRawType> arr(parray);
  begin = arr.GetLowerBound();
  end = arr.GetUpperBound();
  std::stringstream ss;
  ss << "[";
  for (long index = begin; index <= end; index++) {
    CComVariant vValue = arr.GetAt(index);
    HRESULT hr = vValue.ChangeType(VT_BSTR);
    if (FAILED(hr)) throw wmi_exception(hr, "Failed to convert array to string");
    // A VT_BSTR element may hold a NULL BSTR (an empty string in COM); handing
    // it to std::wstring is UB.
    ss << (vValue.bstrVal ? utf8::cvt<std::string>(vValue.bstrVal) : std::string());
    if (index < end) {
      ss << ", ";
    }
  }
  ss << "]";
  return ss.str();
}

std::string row::get_string(const std::string &col) const {
  const CComBSTR bCol(utf8::cvt<std::wstring>(col).c_str());
  CComVariant vValue;
  HRESULT hr = row_obj->Get(bCol, 0, &vValue, nullptr, nullptr);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to get value for " + col);
  if (vValue.vt == VT_NULL) return "<NULL>";

  if (vValue.vt == (VT_ARRAY | VT_BSTR)) {
    return get_array<BSTR>(vValue.parray);
  }
  if (vValue.vt == (VT_ARRAY | VT_I1)) {
    return get_array<CHAR>(vValue.parray);
  }
  if (vValue.vt == (VT_ARRAY | VT_I2)) {
    return get_array<SHORT>(vValue.parray);
  }
  if (vValue.vt == (VT_ARRAY | VT_I4)) {
    return get_array<INT>(vValue.parray);
  }
  if (vValue.vt == (VT_ARRAY | VT_I8)) {
    return get_array<LONGLONG>(vValue.parray);
  }
  hr = vValue.ChangeType(VT_BSTR);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to convert " + col + " to string");
  const std::wstring wstr = vValue.bstrVal;
  return utf8::cvt<std::string>(wstr);
}

std::string row::to_string() const {
  std::stringstream ss;
  bool first = true;
  for (const std::string &c : columns) {
    if (first)
      first = false;
    else
      ss << ", ";
    try {
      ss << get_string(c);
    } catch (...) {
      ss << "???";
    }
  }
  return ss.str();
}

boost::optional<long long> row::get_int_opt(const std::string &col) const {
  const CComBSTR bCol(utf8::cvt<std::wstring>(col).c_str());
  CComVariant vValue;
  HRESULT hr = row_obj->Get(bCol, 0, &vValue, nullptr, nullptr);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to get value for " + col);
  if (vValue.vt == VT_NULL || vValue.vt == VT_EMPTY) return boost::none;
  hr = vValue.ChangeType(VT_I8);
  if (SUCCEEDED(hr)) return vValue.llVal;
  hr = vValue.ChangeType(VT_UI8);
  if (SUCCEEDED(hr)) return static_cast<long long>(vValue.ullVal);
  throw wmi_exception(hr, "Failed to convert " + col + " to number");
}

boost::optional<double> row::get_float_opt(const std::string &col) const {
  const CComBSTR bCol(utf8::cvt<std::wstring>(col).c_str());
  CComVariant vValue;
  HRESULT hr = row_obj->Get(bCol, 0, &vValue, nullptr, nullptr);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to get value for " + col);
  if (vValue.vt == VT_NULL || vValue.vt == VT_EMPTY) return boost::none;
  if (vValue.vt == VT_R4) return static_cast<double>(vValue.fltVal);
  if (vValue.vt == VT_R8) return vValue.dblVal;
  hr = vValue.ChangeType(VT_R8);
  if (SUCCEEDED(hr)) return vValue.dblVal;
  throw wmi_exception(hr, "Failed to convert " + col + " to number");
}

long long row::get_int(const std::string &col) const {
  const boost::optional<long long> value = get_int_opt(col);
  if (!value) throw wmi_exception(DISP_E_TYPEMISMATCH, col + " is NULL (use get_int_opt for optional fields)");
  return value.value();
}

long long row::get_counter(const std::string &col) const {
  const CComBSTR bCol(utf8::cvt<std::wstring>(col).c_str());
  CComVariant vValue;
  const HRESULT hr = row_obj->Get(bCol, 0, &vValue, nullptr, nullptr);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to get value for " + col);
  // A uint32 comes as VT_I4 with its bits unchanged, a uint64 as a string.
  if (vValue.vt == VT_I4) return static_cast<std::uint32_t>(vValue.lVal);
  return get_int(col);
}

bool row::is_32_bit(const std::string &col) const {
  const CComBSTR bCol(utf8::cvt<std::wstring>(col).c_str());
  CComVariant vValue;
  const HRESULT hr = row_obj->Get(bCol, 0, &vValue, nullptr, nullptr);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to get value for " + col);
  return vValue.vt == VT_I4;
}

std::string row::get_string_or_empty(const std::string &col) const {
  try {
    const std::string value = get_string(col);
    return value == "<NULL>" ? std::string() : value;
  } catch (const wmi_exception &) {
    return {};
  }
}

long long row::get_int_or(const std::string &col, const long long def) const {
  try {
    return get_int_opt(col).get_value_or(def);
  } catch (const wmi_exception &) {
    return def;
  }
}

namespace {
// How long one Next() call on an abortable enumerator waits before the abort
// event is re-checked. Bounds how long a stop request can go unnoticed while a
// provider is stalled; it costs nothing on a responsive provider, which
// returns the row before the timeout.
const long abort_poll_ms = 250;

bool is_signalled(HANDLE event) { return event != nullptr && WaitForSingleObject(event, 0) == WAIT_OBJECT_0; }
}  // namespace

bool row_enumerator::has_next() {
  ULONG retcnt;
  if (row_instance.row_obj) row_instance.row_obj.Release();
  if (abort_event == nullptr) {
    const HRESULT hr = enumerator_obj->Next(WBEM_INFINITE, 1L, &row_instance.row_obj, &retcnt);
    if (FAILED(hr)) throw wmi_exception(hr, "Enumeration failed: " + ComError::getComError(hr));
    return hr == WBEM_S_NO_ERROR;
  }
  for (;;) {
    const HRESULT hr = enumerator_obj->Next(abort_poll_ms, 1L, &row_instance.row_obj, &retcnt);
    if (hr == WBEM_S_TIMEDOUT) {
      if (!is_signalled(abort_event)) continue;
      // Releasing the enumerator cancels the semisynchronous operation on the
      // WMI side, so the provider stops working on a result nobody will read.
      enumerator_obj.Release();
      throw wmi_aborted();
    }
    if (FAILED(hr)) throw wmi_exception(hr, "Enumeration failed: " + ComError::getComError(hr));
    return hr == WBEM_S_NO_ERROR;
  }
}

row &row_enumerator::get_next() { return row_instance; }

std::list<std::string> header_enumerator::get() const {
  std::list<std::string> ret;

  ULONG retcnt;
  CComPtr<IWbemClassObject> row;
  HRESULT hr = enumerator_obj->Next(WBEM_INFINITE, 1L, &row, &retcnt);
  if (FAILED(hr) || !row) throw wmi_exception(hr, "Failed to enumerate columns: " + ComError::getComError(hr));
  if (retcnt == 0) throw wmi_exception(ERROR_SUCCESS, "We got no results");

  SAFEARRAY *pstrNames;
  hr = row->GetNames(nullptr, WBEM_FLAG_ALWAYS | WBEM_FLAG_NONSYSTEM_ONLY, nullptr, &pstrNames);
  if (FAILED(hr)) throw wmi_exception(hr, "Failed to fetch columns:" + ComError::getComError(hr));

  CComSafeArray<BSTR> arr = pstrNames;
  const long begin = arr.GetLowerBound();
  const long end = arr.GetUpperBound();
  for (long index = begin; index <= end; index++) {
    const CComBSTR bColumn = arr.GetAt(index);
    const std::string column = utf8::cvt<std::string>(bColumn.m_str);
    ret.push_back(column);
  }
  return ret;
}
row_enumerator query::execute() { return execute(nullptr); }

row_enumerator query::execute(HANDLE abort_event) {
  // A stop that is already pending: do not even connect to WMI.
  if (is_signalled(abort_event)) throw wmi_aborted();
  row_enumerator ret(columns, abort_event);
  const CComBSTR strQL(L"WQL");
  const CComBSTR strQuery(utf8::cvt<std::wstring>(wql_query).c_str());

  // Semisynchronous (RETURN_IMMEDIATELY) only when abortable: ExecQuery then
  // returns before the provider has produced anything and the rows arrive
  // through the bounded Next() waits in has_next(). Without an abort event
  // the plain synchronous query is kept for the request-handler callers.
  const long flags = abort_event != nullptr ? (WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY) : WBEM_FLAG_FORWARD_ONLY;
  const HRESULT hr = instance.get()->ExecQuery(strQL, strQuery, flags, nullptr, &ret.enumerator_obj);
  if (FAILED(hr))
    throw wmi_exception(hr, "ExecQuery of '" + wql_query + "' failed: " + utf8::cvt<std::string>(ComError::getWMIError(hr)) + ", " + ComError::getComError(hr));
  return ret;
}

row_enumerator classes::get() {
  row_enumerator ret(columns);
  const CComBSTR strSuperClass = utf8::cvt<std::wstring>(super_class).c_str();
  const HRESULT hr = instance.get()->CreateClassEnum(
      strSuperClass, WBEM_FLAG_DEEP | WBEM_FLAG_USE_AMENDED_QUALIFIERS | WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY, nullptr, &ret.enumerator_obj);
  if (FAILED(hr)) throw wmi_exception(hr, "CreateInstanceEnum failed: " + ComError::getComError(hr) + ")");
  return ret;
}

row_enumerator instances::get() {
  row_enumerator ret(columns);
  const CComBSTR strSuperClass = utf8::cvt<std::wstring>(super_class).c_str();
  const HRESULT hr = instance.get()->CreateInstanceEnum(
      strSuperClass, WBEM_FLAG_SHALLOW | WBEM_FLAG_USE_AMENDED_QUALIFIERS | WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY, nullptr,
      &ret.enumerator_obj);
  if (FAILED(hr)) {
    throw wmi_exception(hr, "CreateInstanceEnum failed: " + ComError::getComError(hr));
  }
  return ret;
}

std::list<std::string> query::get_columns() {
  if (!columns.empty()) return columns;
  const CComBSTR strQL(L"WQL");
  const CComBSTR strQuery(utf8::cvt<std::wstring>(wql_query).c_str());

  header_enumerator enumerator;
  const HRESULT hr = instance.get()->ExecQuery(strQL, strQuery, WBEM_FLAG_PROTOTYPE, nullptr, &enumerator.enumerator_obj);
  if (FAILED(hr)) {
    std::string prefix = "Failed to execute query: ";
    if (hr == WBEM_E_INVALID_QUERY) {
      prefix = "Invalid query " + wql_query;
    }
    throw wmi_exception(hr, prefix + ComError::getComError(hr));
  }
  columns = enumerator.get();
  return columns;
}

std::string ComError::getComError(HRESULT hr) { return error::com::get(hr); }
}  // namespace wmi_impl